use super::*;
use crate::libraries::LOCAL;
use eframe::egui::{Painter, Shape};
use std::hash::{BuildHasher, RandomState};

const WIDTH: f32 = 144.0;
const HEIGHT: f32 = 32.0;
pub(super) const INSET: f32 = 6.;
pub(super) const TRACK_HEIGHT: f32 = HEIGHT + INSET;
pub(super) const BAR_HEIGHT: f32 = TRACK_HEIGHT + INSET;
const FOOT: f32 = 4.0;
const SIDE: f32 = 3.5;
const BUTTON: f32 = 20.0;
const BUTTON_GAP: f32 = 3.;

pub(super) enum Action {
    Select(u64),
    Close(u64),
    Edit(u64),
    Disconnect(u64),
    Reconnect(u64),
    TogglePlayback(u64),
    NewLocal,
    NewRemote,
    Move(usize, usize),
}

#[derive(Default)]
pub(super) struct TabStrip {
    first: usize,
    capacity: usize,
    selected: Option<usize>,
    start: f32,
    began: f64,
    wheel: f32,
    repeat: Option<(f64, bool)>,
    drag: Option<(usize, f64)>,
    scan_phases: Vec<(f64, u64)>,
}

/* trace AppKit's open outline from the left foot to the right foot.
the base midpoint can see both concave flares, so fill from there. */
fn surface(p: &Painter, rect: Rect, selected: bool, hot: bool) {
    let colors = palette(p.ctx());
    let left = rect.left() + SIDE;
    let right = rect.right() - SIDE;
    let top = rect.top() + 1.0;
    let base = rect.bottom()
        - if selected {
            0.5
        } else {
            1.0
        };
    let mut edge = Vec::with_capacity(36);
    for (x, y, r, from, to) in [
        (left - FOOT, base - FOOT, FOOT, 90., 0.),
        (left + 10., top + 10., 10., 180., 270.),
        (right - 10., top + 10., 10., 270., 360.),
        (right + FOOT, base - FOOT, FOOT, 180., 90.),
    ] {
        for i in 0..=8 {
            let angle = (from + (to - from) * i as f32 / 8.).to_radians();
            edge.push(pos2(x + r * angle.cos(), y + r * angle.sin()));
        }
    }
    let color = if selected {
        colors.tile
    } else if hot {
        colors.line
    } else {
        colors.panel
    };
    let mut mesh = egui::Mesh::default();
    mesh.colored_vertex(pos2(rect.center().x, base), color);
    for (i, &point) in edge.iter().enumerate() {
        mesh.colored_vertex(point, color);
        if i > 0 {
            mesh.add_triangle(0, i as u32, i as u32 + 1);
        }
    }
    p.add(Shape::mesh(mesh));
    if selected {
        p.rect_filled(
            Rect::from_min_max(pos2(left - FOOT, base - 0.5), pos2(right + FOOT, base + 0.5)),
            0,
            colors.tile,
        );
    }
    p.add(Shape::line(
        edge,
        Stroke::new(
            1.0,
            if selected {
                colors.outline
            } else {
                color
            },
        ),
    ));
}

fn scan_underline(ui: &Ui, tab: Rect, offset: f64, now: f64, reduced: bool) {
    let accent = palette(ui.ctx()).accent;
    let track = tab.shrink2(vec2(11., 0.));
    let rail = Rect::from_min_size(pos2(track.left(), tab.bottom() - 4.), vec2(track.width(), 2.));
    let p = ui.painter();
    p.rect_filled(rail, 1, accent.gamma_multiply(0.16));
    let segment = |from: f32, to: f32| {
        let left = rail.left() + rail.width() * from;
        let right = rail.left() + rail.width() * to;
        let rect = Rect::from_min_max(pos2(left, rail.top()), pos2(right, rail.bottom()));
        p.add(egui::epaint::RectShape::filled(rect, 1, accent).with_round_to_pixels(false));
    };
    if reduced {
        segment(0.31, 0.69);
        return;
    }

    /* blend linear travel with smoothstep to keep both ends moving through the wrap. */
    ui.ctx().request_repaint();
    let period = (1.1 + 0.004 * f64::from(rail.width())).clamp(1.35, 1.85);
    let phase = (now / period + offset).fract() as f32;
    let ease = |t: f32| 0.5 * t + 0.5 * t * t * (3. - 2. * t);
    let head = phase + 0.28;
    segment(ease(phase), ease(head.min(1.)));
    if head > 1. {
        segment(0., ease(head - 1.));
    }
}

impl TabStrip {
    fn scan_phase(&mut self, id: u64) -> f64 {
        let phases = &mut self.scan_phases;
        if let Some(&(phase, _)) = phases.iter().find(|&&(_, key)| key == id) {
            return phase;
        }

        /* split the largest gap, including the gap across the end of the cycle.
        a little variation keeps simultaneous scans from moving in lockstep. */
        let random = RandomState::new().hash_one(id) as f64 / u64::MAX as f64;
        let phase = if let Some(&(last, _)) = phases.last() {
            let mut start = last;
            let mut gap = 1. + phases[0].0 - last;
            for pair in phases.windows(2) {
                let width = pair[1].0 - pair[0].0;
                if width > gap {
                    start = pair[0].0;
                    gap = width;
                }
            }
            (start + gap * (0.4 + 0.2 * random)).fract()
        } else {
            random
        };
        phases.push((phase, id));
        phases.sort_unstable_by(|a, b| a.0.total_cmp(&b.0));
        phase
    }

    fn offset(&self, now: f64, reduced: bool) -> f32 {
        let t = ((now - self.began) / 0.17).clamp(0., 1.) as f32;
        if reduced || t >= 1. {
            return self.first as f32;
        }
        self.start + (self.first as f32 - self.start) * t * t * (3. - 2. * t)
    }

    fn page(&mut self, direction: i32, max: usize, now: f64, animate: bool) {
        let first = self.first.saturating_add_signed(direction as isize).min(max);
        if self.first != first {
            self.start = if animate {
                self.offset(now, false)
            } else {
                first as f32
            };
            self.began = now;
            self.first = first;
        }
    }

    fn layout(&mut self, width: f32, count: usize, selected: usize) -> f32 {
        let step = if count == 1 {
            104.0
        } else {
            WIDTH
        };
        let room = width - 2. * FOOT - INSET - BUTTON;
        let capacity = if count as f32 * step > room {
            (((room - 2. * (BUTTON + BUTTON_GAP)) / step).floor() as usize).max(1)
        } else {
            count
        };
        let reveal = self.selected != Some(selected)
            || (self.first..self.first + self.capacity).contains(&selected)
                && self.capacity != capacity;
        self.selected = Some(selected);
        self.capacity = capacity;
        let old = self.first;
        if reveal {
            self.first = self.first.clamp((selected + 1).saturating_sub(capacity), selected);
        }
        self.first = self.first.min(count - capacity);
        if self.first != old {
            self.start = self.first as f32;
        }
        step
    }

    pub(super) fn show(
        &mut self,
        ui: &mut Ui,
        library: &Library,
        reduced: bool,
        width: f32,
        bar: Rect,
    ) -> Option<Action> {
        let colors = palette(ui.ctx());
        let settings = library.settings();
        let tabs = &settings.tabs;
        self.scan_phases
            .retain(|&(_, id)| tabs.contains(&id) && library.scan_updates(id).is_some());
        let active = tabs.iter().position(|id| *id == settings.selected).unwrap();
        let step = self.layout(width, tabs.len(), active);
        let max = tabs.len() - self.capacity;
        let now = ui.input(|i| i.time);
        let (track, _) = ui.allocate_exact_size(vec2(width, TRACK_HEIGHT), Sense::hover());
        let strip = track.with_min_y(track.top() + INSET);
        let viewport = strip.with_max_x(strip.left() + step * self.capacity as f32 + 2. * FOOT);
        let mut control = Rect::from_min_size(
            pos2(viewport.right() + INSET, track.center().y - BUTTON * 0.5),
            vec2(BUTTON, BUTTON),
        );
        let mut action = None;
        let add =
            round_button(ui, control, Symbol::Add, "Add library", true, Id::unique("new-tab"));
        egui::Popup::menu(&add).show(|ui| {
            ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
            if ui.button("New local library…").clicked() {
                action = Some(Action::NewLocal);
            }
            if ui.button("New remote library…").clicked() {
                action = Some(Action::NewRemote);
            }
        });
        if max > 0 {
            let mut held = false;
            for (direction, enabled, label) in [
                (-1, self.first > 0, "Scroll tabs left"),
                (1, self.first < max, "Scroll tabs right"),
            ] {
                control = control.translate(vec2(BUTTON + BUTTON_GAP, 0.));
                let arrow = round_button(
                    ui,
                    control,
                    Symbol::Arrow(direction),
                    label,
                    enabled,
                    Id::unique(label),
                );
                if arrow.is_pointer_button_down_on() && enabled {
                    held = true;
                    let (next, _) = *self.repeat.get_or_insert((now + 0.4, false));
                    if now >= next {
                        self.page(direction, max, now, true);
                        self.repeat = Some((now + 0.2, true));
                    }
                    ui.ctx().request_repaint_after(Duration::from_millis(30));
                }
                if enabled && arrow.clicked() && !self.repeat.is_some_and(|(_, repeated)| repeated)
                {
                    self.page(direction, max, now, true);
                    ui.ctx().request_repaint();
                }
            }
            if !held {
                self.repeat = None;
            }
            if ui.rect_contains_pointer(strip) {
                self.wheel += ui.input(|i| i.smooth_scroll_delta.x);
                if self.wheel.abs() >= step / 2. {
                    self.page(-self.wheel.signum() as i32, max, now, true);
                    self.wheel = 0.;
                }
            }
        }
        let offset = self.offset(now, reduced).min(max as f32);
        if offset != self.first as f32 {
            ui.ctx().request_repaint();
        }
        let bar_painter = ui.painter().clone();
        let mut child = ui.new_child(UiBuilder::new().max_rect(viewport));
        child.set_clip_rect(ui.clip_rect().intersect(viewport.expand2(vec2(0.0, 1.0))));
        let ui = &child;
        let rect = |i: usize| {
            Rect::from_min_size(
                viewport.min + vec2(FOOT + (i as f32 - offset) * step, 0.),
                vec2(step, HEIGHT),
            )
        };
        let first = offset.floor() as usize;
        let end = (offset.ceil() as usize + self.capacity).min(tabs.len());
        for i in (first..end)
            .filter(|i| *i != active)
            .chain(Some(active).filter(|i| (first..end).contains(i)))
        {
            let id = tabs[i];
            let tab = rect(i);
            let remote = settings.remote(id).is_some();
            let offline = library.offline_reason(id);
            let label = if id == LOCAL && library.daemon_mode() {
                "Local (daemon)"
            } else {
                settings.title(id)
            };
            let title = if offline.is_none() && !library.ready(id) {
                format!("{label}…")
            } else {
                label.to_owned()
            };
            let content = tab.with_max_x(
                tab.right()
                    - if id != LOCAL {
                        BUTTON + 4.
                    } else {
                        0.
                    },
            );
            let key = Id::unique(("tab", id));
            let hit = ui.interact(tab, key, Sense::click_and_drag());
            hit.widget_info(|| {
                egui::WidgetInfo::selected(egui::Role::Tab, true, i == active, label)
            });
            let p = ui.painter();
            surface(p, tab, i == active, hit.hovered() || hit.has_focus());
            let scan = library.scan_updates(id);
            if scan.is_some() {
                scan_underline(ui, tab, self.scan_phase(id), now, reduced);
            }
            let color = if offline.is_some() {
                colors.muted
            } else {
                colors.text
            };
            let mut job =
                egui::text::LayoutJob::simple_singleline(title, FontId::proportional(13.), color);
            job.wrap.max_width = content.width() - 46.;
            job.wrap.max_rows = 1;
            job.wrap.break_anywhere = true;
            let galley = p.layout_job(job);
            let x = (content.center().x - (22. + galley.size().x) / 2.).floor();
            let image = Rect::from_min_size(pos2(x, tab.center().y - 8.), vec2(16., 16.));
            let icon = if !remote && !(id == LOCAL && library.daemon_mode()) {
                Icon::Desktop
            } else if library.controls_server(id) {
                Icon::Server
            } else {
                Icon::Live
            };
            let tint = if offline.is_some() {
                colors.text.gamma_multiply(0.65)
            } else {
                colors.text
            };
            glyph(p, image.center(), icon, tint, image.width());
            if offline.is_some() {
                let slash = image.shrink(2.);
                for (width, color) in [(3.5, colors.base), (1.75, colors.red)] {
                    p.line_segment(
                        [slash.left_top(), slash.right_bottom()],
                        Stroke::new(width, color),
                    );
                }
            }
            p.galley(pos2(x + 22., (tab.center().y - galley.size().y / 2.).floor()), galley, color);
            if hit.clicked() {
                action = Some(Action::Select(id));
            }
            if hit.drag_started() {
                self.drag = Some((i, now + 0.24));
            }
            if id != LOCAL {
                hit.context_menu(|ui| {
                    ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
                    if !remote {
                        if ui.button("Edit Library…").clicked() {
                            action = Some(Action::Edit(id));
                            ui.close();
                        }
                        return;
                    }
                    let (label, command) = if offline.is_some() {
                        ("Reconnect", Action::Reconnect(id))
                    } else {
                        ("Disconnect", Action::Disconnect(id))
                    };
                    if ui.button(label).clicked() {
                        action = Some(command);
                        ui.close();
                    }
                    let mode = if library.controls_server(id) {
                        "Stream to this computer"
                    } else {
                        "Control playback on the server"
                    };
                    if ui.button(mode).clicked() {
                        action = Some(Action::TogglePlayback(id));
                        ui.close();
                    }
                    if ui.button("Edit Connection…").clicked() {
                        action = Some(Action::Edit(id));
                        ui.close();
                    }
                });
                let close = Rect::from_min_size(
                    tab.right_top() + vec2(-BUTTON - 9., (HEIGHT - BUTTON) * 0.5),
                    vec2(BUTTON, BUTTON),
                );
                if round_button(
                    ui,
                    close,
                    Symbol::Close,
                    &format!("Close {label}"),
                    true,
                    key.with("close"),
                )
                .clicked()
                    || hit.middle_clicked()
                {
                    action = Some(Action::Close(id));
                }
            }
            hit.on_hover_text(offline.map_or_else(
                || match scan {
                    Some(count) => format!("Indexing {label}\nTracks processed: {count}"),
                    None => label.into(),
                },
                |error| {
                    let action = if remote {
                        "Right-click to reconnect."
                    } else {
                        "Click to reconnect."
                    };
                    format!("{label} — Offline. {action}\n{error}")
                },
            ));
        }
        /* paint the divider last so no inactive tab can cover it. leave
        only the selected tab open, even halfway through a slide. */
        let y = strip.bottom() - 0.5;
        let stroke = Stroke::new(1., colors.outline);
        if (first..end).contains(&active) {
            let tab = rect(active);
            let left = (tab.left() + SIDE - FOOT).max(viewport.left());
            let right = (tab.right() - SIDE + FOOT).min(viewport.right());
            bar_painter.hline(bar.left()..=left, y, stroke);
            bar_painter.hline(right..=bar.right(), y, stroke);
        } else {
            bar_painter.hline(bar.x_range(), y, stroke);
        }
        if let Some((from, next)) = self.drag {
            ui.ctx().set_cursor_icon(egui::CursorIcon::Grabbing);
            if let Some(point) = ui
                .input(|i| i.pointer.interact_pos())
                .filter(|pt| viewport.expand2(vec2(12., 8.)).contains(*pt))
            {
                if now >= next {
                    let direction = if point.x < viewport.left() + 12. {
                        -1
                    } else if point.x > viewport.right() - 12. {
                        1
                    } else {
                        0
                    };
                    self.page(direction, max, now, false);
                    self.drag = Some((from, now + 0.24));
                }
                let to = (((point.x - viewport.left() - FOOT) / step + offset).floor() as usize)
                    .clamp(first, end - 1);
                if from != to {
                    let x = if from > to {
                        rect(to).left()
                    } else {
                        rect(to).right()
                    };
                    ui.painter().vline(
                        x,
                        viewport.shrink(3.).y_range(),
                        Stroke::new(2., colors.accent),
                    );
                    if ui.input(|i| i.pointer.primary_released()) {
                        action = Some(Action::Move(from, to));
                    }
                }
            }
            if !ui.input(|i| i.pointer.primary_down()) {
                self.drag = None;
            } else {
                ui.ctx().request_repaint_after(Duration::from_millis(30));
            }
        }
        action
    }
}
