/* frontend state shared by the renderer and SDK adapter. identities include the
source revision because track and category IDs only make sense in one library. */
use std::{
    collections::{BTreeMap, BTreeSet, HashSet},
    time::{Duration, Instant},
};

pub const ROW_HEIGHT: f32 = 30.0;
pub const CATEGORY_PAGE_SIZE: usize = 100;
pub const SPECTRUM_INTERVAL: Duration = Duration::from_millis(67);
pub const SEARCH_DELAY: Duration = Duration::from_millis(180);
pub const REMOTE_SETTLE: Duration = Duration::from_millis(350);

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Choice {
    pub id: i64,
    pub name: String,
}

/// A readable label for a category while preserving its underlying value.
pub fn category_label(value: &str) -> &str {
    if value.trim().is_empty() {
        "(Unknown)"
    } else {
        value
    }
}

#[derive(Clone, Debug, Default)]
pub struct Row {
    pub library_name: Option<String>,
    pub unavailable: bool,
    pub id: i64,
    pub source_id: Option<i32>,
    pub title: String,
    pub artist: String,
    pub album: String,
    pub genre: String,
    pub duration: f64,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum Page {
    #[default]
    Library,
    Queue,
    Playlist(i64),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Column {
    Number,
    Title,
    Artist,
    Album,
    Time,
    Library,
}
impl Column {
    pub fn label(self) -> &'static str {
        match self {
            Self::Number => "#",
            Self::Title => "Title",
            Self::Artist => "Artist",
            Self::Album => "Album",
            Self::Time => "Time",
            Self::Library => "Library",
        }
    }
    pub fn order(self) -> Option<::musikcore::Sort> {
        Some(match self {
            Self::Number | Self::Library => return None,
            Self::Title => ::musikcore::Sort::Title,
            Self::Artist => ::musikcore::Sort::Artist,
            Self::Album => ::musikcore::Sort::Album,
            Self::Time => ::musikcore::Sort::Duration,
        })
    }
}

/* positions distinguish duplicate playlist entries. the anchor stays fixed
while Shift extends a range; focus is the row operated on by Enter/arrows. */
#[derive(Clone, Debug, Default)]
pub struct RowSelection {
    pub rows: BTreeSet<usize>,
    pub focus: Option<usize>,
    anchor: Option<usize>,
}
impl RowSelection {
    pub fn discard_prefix(&mut self, count: usize) {
        self.rows = self.rows.range(count..).map(|row| row - count).collect();
        self.focus = self.focus.and_then(|row| row.checked_sub(count));
        self.anchor = self.anchor.and_then(|row| row.checked_sub(count));
    }

    pub fn clear(&mut self) {
        *self = Self::default();
    }
    pub fn select(&mut self, row: usize, extend: bool, toggle: bool) {
        if extend {
            let anchor = self.anchor.unwrap_or(row);
            if !toggle {
                self.rows.clear();
            }
            self.rows.extend(anchor.min(row)..=anchor.max(row));
            self.anchor = Some(anchor);
        } else {
            if !toggle {
                self.rows.clear();
            }
            if !toggle || !self.rows.remove(&row) {
                self.rows.insert(row);
            }
            self.anchor = Some(row);
        }
        self.focus = Some(row);
    }
    pub fn all(&mut self, count: usize) {
        self.rows = (0..count).collect();
        self.focus = count.checked_sub(1);
        self.anchor = (count > 0).then_some(0);
    }
}

/* remove and move by position so equal track IDs remain separate entries. */
pub fn move_rows<T: Clone>(
    values: &mut Vec<T>,
    rows: &[usize],
    insertion: usize,
) -> Option<Vec<usize>> {
    if rows.is_empty()
        || rows.windows(2).any(|pair| pair[0] >= pair[1])
        || rows.last().is_some_and(|row| *row >= values.len())
        || insertion > values.len()
    {
        return None;
    }
    let selected: Vec<_> = rows.iter().map(|row| values[*row].clone()).collect();
    let target = insertion - rows.iter().filter(|row| **row < insertion).count();
    for row in rows.iter().rev() {
        values.remove(*row);
    }
    let result = (target..target + selected.len()).collect();
    values.splice(target..target, selected);
    Some(result)
}

#[derive(Default)]
pub struct Category {
    /* only loaded rows occupy storage; their keys are server result positions. */
    pub choices: BTreeMap<usize, Choice>,
    pub selected: Vec<Choice>,
    pub name_filter: String,
    pub matching_keys: Option<Vec<i64>>,
    pub anchor: Option<i64>,
    pub total: usize,
    pub failed_pages: HashSet<usize>,
    pub(crate) pinned: Vec<Choice>,
}

#[derive(Debug, PartialEq, Eq)]
pub enum CategoryPageUpdate {
    Applied,
    Changed,
    Empty,
}

impl Category {
    pub fn replace(&mut self, values: Vec<Choice>) {
        self.total = values.len();
        self.choices = values.into_iter().enumerate().collect();
        self.pinned = self
            .selected
            .iter()
            .filter(|choice| !self.choices.values().any(|value| value.id == choice.id))
            .cloned()
            .collect();
        self.failed_pages.clear();
    }

    /* selected entries outside the loaded results remain reachable above the list. */
    pub fn row_count(&self) -> usize {
        self.total.saturating_add(self.pinned.len())
    }
    pub fn choice_at(&self, row: usize) -> Option<&Choice> {
        if row < self.pinned.len() {
            self.pinned.get(row)
        } else {
            self.choices.get(&(row - self.pinned.len()))
        }
    }
    pub fn position(&self, id: i64) -> Option<usize> {
        self.pinned.iter().position(|choice| choice.id == id).or_else(|| {
            self.choices
                .iter()
                .find(|(_, choice)| choice.id == id)
                .map(|(row, _)| row + self.pinned.len())
        })
    }
    pub fn page_offset(&self, row: usize) -> usize {
        row.saturating_sub(self.pinned.len()) / CATEGORY_PAGE_SIZE * CATEGORY_PAGE_SIZE
    }
    pub fn missing_pages(&self, rows: std::ops::Range<usize>) -> Vec<usize> {
        let start = rows.start.saturating_sub(self.pinned.len()).min(self.total);
        let end = rows.end.saturating_sub(self.pinned.len()).min(self.total);
        if start >= end {
            return Vec::new();
        }
        (start / CATEGORY_PAGE_SIZE..=(end - 1) / CATEGORY_PAGE_SIZE)
            .map(|page| page * CATEGORY_PAGE_SIZE)
            .filter(|offset| !self.failed_pages.contains(offset))
            .filter(|offset| {
                (*offset..offset.saturating_add(CATEGORY_PAGE_SIZE).min(self.total))
                    .any(|row| !self.choices.contains_key(&row))
            })
            .collect()
    }

    pub fn select(&mut self, choice: Choice, extend: bool, toggle: bool) -> bool {
        let Some(row) = self.position(choice.id) else {
            return false;
        };
        let anchor = self.anchor.and_then(|id| self.position(id));
        /* never silently omit unknown category IDs from a shift-selected filter. */
        if extend
            && let Some(anchor) = anchor
            && (anchor.min(row)..=anchor.max(row)).any(|row| self.choice_at(row).is_none())
        {
            return false;
        }
        let mut selection = RowSelection {
            rows: self.selected.iter().filter_map(|choice| self.position(choice.id)).collect(),
            anchor,
            ..Default::default()
        };
        selection.select(row, extend, toggle);
        self.selected =
            selection.rows.iter().filter_map(|row| self.choice_at(*row).cloned()).collect();
        self.anchor = selection.anchor.and_then(|row| self.choice_at(row)).map(|choice| choice.id);
        true
    }
    pub fn active(&self) -> bool {
        !self.selected.is_empty() || !self.name_filter.is_empty()
    }
    pub fn keys(&self) -> Vec<i64> {
        if self.selected.is_empty() {
            self.matching_keys.clone().unwrap_or_default()
        } else {
            self.selected.iter().map(|choice| choice.id).collect()
        }
    }

    pub fn apply_page(
        &mut self,
        offset: usize,
        total: usize,
        values: Vec<Choice>,
    ) -> CategoryPageUpdate {
        if offset > total || values.len() > total - offset || (offset > 0 && total != self.total) {
            return CategoryPageUpdate::Changed;
        }
        if values.is_empty() && offset < total {
            self.failed_pages.insert(offset);
            return CategoryPageUpdate::Empty;
        }
        if offset == 0 {
            self.replace(values);
        } else {
            /* an ID moving between independently read pages means the result shifted. */
            if values.iter().enumerate().any(|(index, value)| {
                self.choices
                    .iter()
                    .any(|(row, choice)| choice.id == value.id && *row != offset + index)
            }) {
                return CategoryPageUpdate::Changed;
            }
            self.pinned.retain(|choice| !values.iter().any(|value| value.id == choice.id));
            self.choices
                .extend(values.into_iter().enumerate().map(|(row, choice)| (offset + row, choice)));
        }
        self.total = total;
        self.failed_pages.remove(&offset);
        CategoryPageUpdate::Applied
    }
}

/* retain the search's order; category result order is irrelevant to membership. */
pub fn intersect(mut ids: Vec<i64>, categories: &[Vec<i64>], descending: bool) -> Vec<i64> {
    for category in categories {
        let members: HashSet<_> = category.iter().copied().collect();
        ids.retain(|id| members.contains(id));
    }
    if descending {
        ids.reverse();
    }
    ids
}

/* positions, rather than IDs, distinguish duplicate entries in playlists. */
pub fn move_row<T>(values: &mut Vec<T>, from: usize, to: usize) -> bool {
    if from >= values.len() || to >= values.len() || from == to {
        return false;
    }
    let value = values.remove(from);
    values.insert(to, value);
    true
}

pub fn insertion_position(from: usize, target: usize, after: bool) -> usize {
    let insertion = target + usize::from(after);
    insertion.saturating_sub(usize::from(insertion > from))
}

pub fn time(seconds: f64) -> String {
    let seconds = if seconds.is_finite() {
        seconds.max(0.0) as u64
    } else {
        0
    };
    if seconds >= 3600 {
        format!("{}:{:02}:{:02}", seconds / 3600, seconds / 60 % 60, seconds % 60)
    } else {
        format!("{}:{:02}", seconds / 60, seconds % 60)
    }
}

/* request policy keeps geometry-only updates from invalidating loaded metadata. */
pub struct Viewport {
    pub range: std::ops::Range<usize>,
    changed: Instant,
}
impl Default for Viewport {
    fn default() -> Self {
        Self {
            range: 0..0,
            changed: Instant::now() - REMOTE_SETTLE,
        }
    }
}
impl Viewport {
    pub fn update(&mut self, range: std::ops::Range<usize>, now: Instant) {
        if self.range != range {
            self.range = range;
            self.changed = now;
        }
    }
    pub fn remaining(&self, remote: bool, now: Instant) -> Duration {
        if remote {
            REMOTE_SETTLE.saturating_sub(now.saturating_duration_since(self.changed))
        } else {
            Duration::ZERO
        }
    }
}

/* levels retain their tails after pause/stop, allowing the UI timer to go idle
only after the meter is dark. decay is elapsed-time based across display rates. */
#[derive(Default)]
pub struct Spectrum {
    pub levels: Vec<f32>,
    edges: Vec<usize>,
    sample_rate: u32,
}
impl Spectrum {
    pub fn update(&mut self, width: f32, bins: Option<(&[f32; 256], u32)>, seconds: f32) -> bool {
        let count = ((width / 12.0) as usize).clamp(8, 64);
        self.levels.resize(count, 0.0);
        /* logarithmic boundaries depend on geometry and format, not FFT values. */
        if let Some((_, rate)) = bins.filter(|(_, rate)| *rate != 0)
            && (self.edges.len() != count + 1 || self.sample_rate != rate)
        {
            self.sample_rate = rate;
            self.edges.resize(count + 1, 1);
            self.edges[0] = 1;
            let upper = ((11050.0 * 512.0 / rate as f32) as usize).clamp(count + 1, 256);
            for band in 1..count {
                let ideal = (65.0 * 170.0_f32.powf(band as f32 / count as f32) * 512.0
                    / rate as f32) as usize;
                self.edges[band] = ideal.clamp(self.edges[band - 1] + 1, upper - (count - band));
            }
            self.edges[count] = upper;
        }
        for band in 0..count {
            let target = bins.filter(|(_, rate)| *rate != 0).map_or(0.0, |(bins, _)| {
                bins[self.edges[band]..self.edges[band + 1]]
                    .iter()
                    .filter(|bin| bin.is_finite())
                    .map(|bin| ((bin - 80.0 + 54.0) / 59.0).clamp(0.0, 1.0))
                    .fold(0.0, f32::max)
            });
            self.levels[band] =
                target.max((self.levels[band] - seconds * (0.044 / 0.045)).max(0.0));
        }
        self.levels.iter().any(|level| *level > 0.0)
    }
}
