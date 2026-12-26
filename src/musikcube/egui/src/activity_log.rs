use crate::{model::RowSelection, widgets::*};
use eframe::egui::{self, FontId, Sense, Ui, vec2};
use std::collections::VecDeque;

const CAPACITY: usize = 65_536;
const ROW_HEIGHT: f32 = 24.0;

struct Entry {
    time: String,
    message: String,
    characters: usize,
}

#[derive(Default)]
pub struct ActivityLog {
    entries: VecDeque<Entry>,
    characters: usize,
    window: Option<LogWindow>,
}

#[derive(Default)]
struct LogWindow {
    selected: RowSelection,
    offset: Option<f32>,
    removed: usize,
}

impl ActivityLog {
    pub fn append(&mut self, message: &str) {
        let time = chrono::Local::now().format("[%H:%M:%S]").to_string();
        let message: String = message.chars().take(4096).collect();
        let characters = time.len() + message.chars().count();
        self.entries.push_back(Entry {
            time,
            message,
            characters,
        });
        self.characters += characters;
        if self.characters > CAPACITY {
            // Trim in batches so a busy log doesn't shift the list on every message.
            let before = self.entries.len();
            while self.characters > CAPACITY - 8192 {
                self.characters -= self.entries.pop_front().unwrap().characters;
            }
            if let Some(window) = &mut self.window {
                let removed = before - self.entries.len();
                window.selected.discard_prefix(removed);
                window.removed += removed;
            }
        }
    }

    pub fn collect(&mut self, logs: Vec<::musikcore::LogEntry>) {
        for entry in logs {
            if matches!(entry.level, ::musikcore::LogLevel::Warning | ::musikcore::LogLevel::Error)
            {
                if entry.tag.is_empty() {
                    self.append(&entry.message);
                } else {
                    self.append(&format!("{} — {}", entry.tag, entry.message));
                }
            }
        }
    }

    pub fn open(&mut self) {
        self.window = Some(LogWindow::default());
    }

    pub fn show(&mut self, ctx: &egui::Context) {
        let Some(window) = &mut self.window else {
            return;
        };
        let mut open = true;
        egui::Window::new("Activity log")
            .open(&mut open)
            .default_size(vec2(640., 340.))
            .min_size(vec2(260., 100.))
            .show(ctx, |ui| window.show(ui, &self.entries));
        if !open {
            self.window = None;
        }
    }

    #[cfg(feature = "checks")]
    pub fn messages(&self) -> impl Iterator<Item = &str> {
        self.entries.iter().map(|entry| entry.message.as_str())
    }
}

impl LogWindow {
    fn show(&mut self, ui: &mut Ui, entries: &VecDeque<Entry>) {
        let colors = palette(ui.ctx());
        if entries.is_empty() {
            ui.colored_label(colors.muted, "No warnings or errors this session.");
            return;
        }
        let focus = ui.interact(
            ui.available_rect_before_wrap(),
            ui.scope_id().with("log"),
            Sense::focusable_noninteractive(),
        );
        if self.offset.is_none() {
            focus.request_focus();
        }
        let mut copy = false;
        if focus.has_focus() {
            if ui.input_mut(|i| i.consume_key(egui::Modifiers::COMMAND, egui::Key::A)) {
                self.selected.all(entries.len());
            }
            copy = ui.input(|i| {
                i.events.contains(&egui::Event::Copy)
                    || (i.modifiers.command && i.key_pressed(egui::Key::C))
            });
        }
        ui.spacing_mut().item_spacing.y = 0.;
        let mut scroll =
            egui::ScrollArea::vertical().stick_to_bottom(true).auto_shrink([false, false]);
        // Reopen at the newest entry. If the reader scrolled up, keep the
        // same message in view when old entries expire.
        if self.offset.is_none() || self.removed > 0 {
            let offset = self.offset.map_or(entries.len() as f32 * ROW_HEIGHT, |y| {
                (y - self.removed as f32 * ROW_HEIGHT).max(0.)
            });
            scroll = scroll.vertical_scroll_offset(offset);
            self.removed = 0;
        }
        let output = scroll.show_rows(ui, ROW_HEIGHT, entries.len(), |ui, range| {
            for index in range {
                let entry = &entries[index];
                let (rect, response) =
                    ui.allocate_exact_size(vec2(ui.available_width(), ROW_HEIGHT), Sense::click());
                let selected = self.selected.rows.contains(&index);
                response.widget_info(|| {
                    egui::WidgetInfo::selected(
                        egui::Role::ListBoxOption,
                        true,
                        selected,
                        &entry.message,
                    )
                });
                if response.clicked() || response.secondary_clicked() {
                    focus.request_focus();
                    if response.clicked() || !selected {
                        let modifiers = ui.input(|i| i.modifiers);
                        self.selected.select(
                            index,
                            modifiers.shift,
                            modifiers.command || modifiers.ctrl,
                        );
                    }
                }
                let (text, muted) =
                    row_surface(ui, rect, index, selected, false, response.hovered());
                let cell = rect.shrink2(vec2(6., 0.));
                clipped_text(ui.painter(), cell, &entry.time, muted, 13., false);
                let clipped = clipped_text_font(
                    ui.painter(),
                    cell.with_min_x(cell.left() + 76.),
                    &entry.message.replace(['\r', '\n', '\t'], " "),
                    text,
                    FontId::proportional(13.),
                    false,
                );
                response.context_menu(|ui| {
                    ui.spacing_mut().button_padding.x = 12.;
                    if ui.button("Copy").clicked() {
                        copy = true;
                        ui.close();
                    }
                    if ui.button("Select all").clicked() {
                        self.selected.all(entries.len());
                        ui.close();
                    }
                });
                if clipped {
                    response.on_hover_text(&entry.message);
                }
            }
        });
        self.offset = Some(output.state.clamped_offset().y);
        if copy && !self.selected.rows.is_empty() {
            let text = self
                .selected
                .rows
                .iter()
                .map(|&index| {
                    let entry = &entries[index];
                    format!("{} {}", entry.time, entry.message)
                })
                .collect::<Vec<_>>()
                .join("\n");
            ui.ctx().copy_text(text);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn trimming_keeps_selection_and_anchor_on_surviving_messages() {
        let mut log = ActivityLog::default();
        log.open();
        for _ in 0..14 {
            log.append(&"音".repeat(5000));
        }
        assert_eq!(log.entries[0].message.chars().count(), 4096);
        log.append("keep me");
        let window = log.window.as_mut().unwrap();
        window.selected.select(0, false, false);
        window.selected.select(14, false, true);
        log.append(&"x".repeat(4096));
        log.append(&"x".repeat(4096));
        assert!(log.characters <= CAPACITY);
        let window = log.window.as_mut().unwrap();
        assert!(window.removed > 0);
        assert_eq!(window.selected.rows.len(), 1);
        let index = window.selected.focus.unwrap();
        assert_eq!(log.entries[index].message, "keep me");
        window.selected.select(index + 1, true, false);
        assert_eq!(window.selected.rows, [index, index + 1].into());
    }
}
