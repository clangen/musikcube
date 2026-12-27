/* shared logical geometry keeps layout and hit targets aligned across scaling,
long metadata and narrow windows. no text measurement may expand these budgets. */
use eframe::egui::{Rect, pos2, vec2};
pub const TRANSPORT_HEIGHT: f32 = 64.0;
pub const BUTTON_GAP: f32 = 2.0;
pub const SPECTRUM_ROWS: usize = 8;

/* fit the entire stack in device pixels before converting back to points.
rounding the bars and gaps independently can clip the first or last row. */
pub fn spectrum_rows(rect: Rect, scale: f32) -> [std::ops::Range<f32>; SPECTRUM_ROWS] {
    let rows = SPECTRUM_ROWS as f32;
    let gaps = rows - 1.0;
    let bottom = (rect.bottom() * scale).round();
    let height = bottom - (rect.top() * scale).round();
    let bar = (2.0 * scale).round().min(((height - gaps) / rows).floor()).max(1.0);
    let gap = scale.round().min(((height - rows * bar) / gaps).floor()).max(1.0);
    let inset = ((height - rows * bar - gaps * gap) / 2.0).floor();
    std::array::from_fn(|row| {
        let end = bottom - inset - row as f32 * (bar + gap);
        (end - bar) / scale..end / scale
    })
}

pub struct Transport {
    pub buttons: Rect,
    pub artwork: Rect,
    pub metadata: Rect,
    pub seek: Rect,
    pub volume: Rect,
}

impl Transport {
    pub fn new(rect: Rect, cover_reveal: f32, flipped: bool) -> Self {
        let left = rect.left() + 12.0;
        let right = rect.right() - 12.0;
        let top = rect.center().y - 25.0;
        // Anchor the grid to one edge. Only the space for track details and
        // seeking changes as the cover appears or disappears.
        let grid_width = (rect.width() / 3.0).min(160.0);
        let (grid_left, art_left, info_right) = if flipped {
            (right - grid_width, left, right - grid_width - 12.0)
        } else {
            (left, left + grid_width + 12.0, right)
        };
        let buttons = Rect::from_min_size(pos2(grid_left, top), vec2(grid_width, 50.0));
        let artwork = Rect::from_min_size(pos2(art_left, top), vec2(50.0 * cover_reveal, 50.0));
        let info = artwork.right() + 10.0 * cover_reveal;
        let volume_width = ((info_right - info) / 3.0).clamp(100.0, 160.0);
        let volume = Rect::from_min_size(
            pos2(info_right - volume_width, top + 2.0),
            vec2(volume_width, 24.0),
        );
        let metadata =
            Rect::from_min_max(pos2(info, top - 2.0), pos2(volume.left() - 8.0, top + 28.0));
        let seek = Rect::from_min_max(pos2(info, top + 28.0), pos2(info_right, top + 52.0));
        Self {
            buttons,
            artwork,
            metadata,
            seek,
            volume,
        }
    }

    pub fn button(&self, row: usize, column: usize) -> Rect {
        let size = (self.buttons.size() - vec2(3.0, 1.0) * BUTTON_GAP) / vec2(4.0, 2.0);
        let offset = vec2(column as f32, row as f32) * (size + vec2(BUTTON_GAP, BUTTON_GAP));
        Rect::from_min_size(self.buttons.min + offset, size)
    }
}

pub struct SearchField {
    pub search: Rect,
    pub input: Rect,
    pub clear: Rect,
}
impl SearchField {
    pub fn new(search: Rect, has_text: bool) -> Self {
        let clear = Rect::from_center_size(
            pos2(search.right() - 18.0, search.center().y),
            vec2(26.0, search.height()),
        );
        let input = Rect::from_min_max(
            pos2(search.left(), search.top() + 1.0),
            pos2(
                if has_text {
                    clear.left()
                } else {
                    search.right() - 8.0
                },
                search.bottom() - 1.0,
            ),
        );
        Self {
            search,
            input,
            clear,
        }
    }
}
