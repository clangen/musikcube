use eframe::egui::{
    self, Color32, FontId, Painter, Rect, Response, Sense, Stroke, Ui, emath::GuiRounding, pos2,
    vec2,
};

pub use crate::appearance::palette;
pub use crate::icons::{Icon, glyph};

pub trait TextEditExt {
    fn select_on_tab(self) -> impl egui::Widget;
}

impl TextEditExt for egui::TextEdit<'_> {
    fn select_on_tab(self) -> impl egui::Widget {
        move |ui: &mut Ui| {
            /* egui can transfer focus on the next pass when tabbing backwards
            or wrapping from the last widget to the first. */
            let tab = egui::Id::unique("text-field-tab");
            let pass = ui.ctx().cumulative_pass_nr();
            if ui.input(|i| {
                i.key_pressed(egui::Key::Tab) && (i.modifiers.is_none() || i.modifiers.shift_only())
            }) {
                ui.data_mut(|data| data.insert_temp(tab, pass));
            }

            let mut output = self.show(ui);
            let response = output.response.response;
            if response.gained_focus()
                && !ui.input(|i| i.pointer.any_pressed() || i.pointer.any_released())
                && ui.data(|data| data.get_temp::<u64>(tab).is_some_and(|last| pass - last <= 1))
            {
                let range = egui::text::CCursorRange::select_all(&output.galley);
                output.state.cursor.set_char_range(Some(range));
                output.state.store(ui.ctx(), response.id);
                ui.ctx().request_repaint();
            }
            response
        }
    }
}

#[derive(Clone, Copy)]
pub enum Symbol {
    Add,
    Close,
    Arrow(i32),
}

pub fn round_button(
    ui: &Ui,
    rect: Rect,
    symbol: Symbol,
    name: &str,
    enabled: bool,
    id: egui::Id,
) -> Response {
    let colors = palette(ui.ctx());
    let enabled = enabled && ui.is_enabled();
    let response = ui.interact(
        rect,
        id,
        if enabled {
            Sense::click()
        } else {
            Sense::hover()
        },
    );
    response.widget_info(|| egui::WidgetInfo::labeled(egui::Role::Button, enabled, name));
    let p = ui.painter();
    let c = rect.center();
    if enabled && (response.hovered() || response.has_focus()) {
        p.circle_filled(
            c,
            9.0,
            if response.is_pointer_button_down_on() {
                colors.control_selection
            } else {
                colors.line
            },
        );
    }
    let color = if enabled {
        colors.text
    } else {
        colors.outline
    };
    match symbol {
        Symbol::Add => {
            for size in [vec2(10.0, 2.0), vec2(2.0, 10.0)] {
                p.rect_filled(Rect::from_center_size(c, size), 0, color);
            }
        }
        Symbol::Close => {
            for x in [-3.0, 3.0] {
                let d = vec2(x, 3.0);
                p.line_segment([c - d, c + d], Stroke::new(1.75, color));
            }
        }
        Symbol::Arrow(direction) => {
            let x = direction as f32;
            p.add(egui::Shape::convex_polygon(
                vec![c + vec2(-2.0 * x, -5.0), c + vec2(3.0 * x, 0.0), c + vec2(-2.0 * x, 5.0)],
                color,
                Stroke::NONE,
            ));
        }
    }
    response.on_hover_text(name)
}

/* custom-painted controls still publish widget metadata for keyboard focus and
accessibility. geometry is shared with rows to avoid mismatched hit targets. */
pub fn icon_button_size(
    ui: &mut Ui,
    icon: Icon,
    name: &str,
    active: bool,
    size: egui::Vec2,
) -> Response {
    let colors = palette(ui.ctx());
    let (rect, response) = ui.allocate_exact_size(size, Sense::click());
    let enabled = ui.is_enabled();
    response.widget_info(|| egui::WidgetInfo::labeled(egui::Role::Button, enabled, name));
    let hover = ui.ctx().animate_bool_with_time(
        response.id.with("hover"),
        response.hovered(),
        ui.style().animation_time,
    );
    let pressed = response.is_pointer_button_down_on();
    let highlighted = enabled && (active || pressed);
    let (fill, ink) = if !enabled {
        (colors.panel, colors.muted.gamma_multiply(0.5))
    } else if pressed {
        (colors.line.lerp_to_gamma(colors.text, 0.10), colors.text)
    } else if active {
        (colors.line.lerp_to_gamma(colors.text, 0.05 * hover), colors.text)
    } else {
        (colors.tile.lerp_to_gamma(colors.line, hover), colors.text)
    };
    let border = if highlighted {
        Stroke::new(ui.ctx().pixels_per_point().recip(), colors.outline)
    } else {
        Stroke::NONE
    };
    ui.painter().rect(rect, 4, fill, border, egui::StrokeKind::Inside);
    if response.has_focus() {
        ui.painter().rect_stroke(
            rect.shrink(2.0),
            3,
            Stroke::new(1.0, ink),
            egui::StrokeKind::Inside,
        );
    }
    glyph(ui.painter(), rect.center(), icon, ink, 16.0);
    response.on_hover_text(name)
}

pub fn clipped_text(
    painter: &Painter,
    rect: Rect,
    text: &str,
    color: Color32,
    size: f32,
    right: bool,
) {
    clipped_text_font(painter, rect, text, color, FontId::proportional(size), right);
}
/* returns whether the displayed text was truncated, for tooltip callers. */
pub fn clipped_text_font(
    painter: &Painter,
    rect: Rect,
    text: &str,
    color: Color32,
    font: FontId,
    right: bool,
) -> bool {
    let mut job = egui::text::LayoutJob::simple_singleline(text.into(), font, color);
    job.wrap.max_width = rect.width().max(0.0);
    job.wrap.max_rows = 1;
    job.wrap.break_anywhere = true;
    let galley = painter.layout_job(job);
    let x = if right {
        rect.right() - galley.size().x
    } else {
        rect.left()
    };
    let pos = pos2(x, rect.center().y - galley.size().y / 2.0);
    let elided = galley.elided;
    /* contained glyphs need no per-cell scissor. retaining the parent clip lets
    adjacent labels share a draw batch. allow for tessellation's pixel snapping. */
    let bounds = galley.mesh_bounds.translate(pos.to_vec2())
        | galley.mesh_bounds.translate(pos.round_to_pixels(galley.pixels_per_point).to_vec2());
    if rect.contains_rect(bounds) {
        painter.galley(pos, galley, color);
    } else {
        painter.with_clip_rect(rect.intersect(painter.clip_rect())).galley(pos, galley, color);
    }
    elided
}
/* return the primary and secondary text colors together with the row fill.
playback takes priority and the outline keeps selection visible. */
pub fn row_surface(
    ui: &Ui,
    rect: Rect,
    index: usize,
    selected: bool,
    playing: bool,
    hovered: bool,
) -> (Color32, Color32) {
    let colors = palette(ui.ctx());
    let painter = ui.painter();
    if playing {
        painter.rect_filled(rect, 4, colors.playing);
        if selected {
            painter.rect_stroke(
                rect,
                4,
                Stroke::new(1., colors.playing_text),
                egui::StrokeKind::Inside,
            );
        }
        return (colors.playing_text, colors.playing_text);
    }
    if selected {
        painter.rect_filled(rect, 4, colors.selected);
        return (colors.selection_text, colors.selection_text);
    }
    if index % 2 == 1 {
        painter.rect_filled(rect, 0, colors.text.gamma_multiply(0.025));
    }
    if hovered {
        painter.rect_filled(rect, 4, colors.text.gamma_multiply(0.07));
    }
    (colors.text, colors.muted)
}

pub fn theme(ctx: &egui::Context) {
    fonts(ctx);
    ctx.all_styles_mut(|style| {
        style.spacing.item_spacing = vec2(4.0, 4.0);
        style.spacing.button_padding = vec2(10.0, 6.0);
        style.spacing.interact_size = vec2(30.0, 30.0);
        style.spacing.slider_width = 100.0;
        style.text_styles.insert(egui::TextStyle::Body, FontId::proportional(13.0));
        style.text_styles.insert(egui::TextStyle::Button, FontId::proportional(13.0));
        style.animation_time = 0.12;
    });
}

/* a thin, predictable slider matches the reference without depending on the
platform theme's handle shape. keyboard arrows retain standard slider behavior. */
pub fn slider(
    ui: &mut Ui,
    width: f32,
    value: &mut f64,
    maximum: f64,
    enabled: bool,
    name: &str,
) -> Response {
    let colors = palette(ui.ctx());
    let (rect, mut response) = ui.allocate_exact_size(
        vec2(width, 24.0),
        if enabled {
            Sense::click_and_drag()
        } else {
            Sense::hover()
        },
    );
    response.widget_info(|| egui::WidgetInfo::slider(enabled, *value, name));
    let rail = rect.shrink2(vec2(8.0, 0.0));
    let previous = *value;
    if enabled {
        if let Some(pointer) = response.interact_pointer_pos() {
            *value = ((pointer.x - rail.left()) / rail.width()).clamp(0.0, 1.0) as f64 * maximum;
        }
        if response.has_focus() {
            let step = maximum / 100.0;
            ui.input(|i| {
                if i.key_pressed(egui::Key::ArrowRight) {
                    *value = (*value + step).min(maximum);
                }
                if i.key_pressed(egui::Key::ArrowLeft) {
                    *value = (*value - step).max(0.0);
                }
            });
        }
    }
    if *value != previous {
        response.mark_changed();
    }
    let fraction = if maximum > 0.0 {
        (*value / maximum).clamp(0.0, 1.0) as f32
    } else {
        0.0
    };
    let knob = pos2(rail.left() + fraction * rail.width(), rail.center().y);
    ui.painter().rect_filled(
        Rect::from_min_max(
            pos2(rail.left(), rail.center().y - 2.0),
            pos2(rail.right(), rail.center().y + 2.0),
        ),
        2,
        if enabled {
            Color32::from_rgb(126, 123, 115)
        } else {
            colors.line
        },
    );
    if enabled {
        ui.painter().rect_filled(
            Rect::from_min_max(
                pos2(rail.left(), rail.center().y - 2.0),
                pos2(knob.x, rail.center().y + 2.0),
            ),
            2,
            colors.accent,
        );
    }
    ui.painter().circle_filled(
        knob,
        if response.hovered() || response.dragged() {
            9.0
        } else {
            8.0
        },
        colors.line,
    );
    ui.painter().circle_filled(
        knob,
        4.0,
        if enabled {
            colors.accent
        } else {
            colors.tile
        },
    );
    if response.has_focus() {
        ui.painter().rect_stroke(
            rect.shrink(0.5),
            4,
            Stroke::new(1.0, colors.text),
            egui::StrokeKind::Inside,
        );
    }
    let tooltip = if name == "Volume" {
        format!("Volume: {:.0}%", *value * 100.0)
    } else {
        format!("{}: {}", name, crate::model::time(*value))
    };
    response.on_hover_text(tooltip)
}

/* use the host's UI-compatible sans serif where available, with egui's bundled
fonts retained as fallback. no system font file is redistributed with the app. */
fn fonts(ctx: &egui::Context) {
    #[cfg(target_os = "macos")]
    let paths = [
        ("/System/Library/Fonts/Supplemental/Arial.ttf", false),
        ("/System/Library/Fonts/Supplemental/Arial Bold.ttf", true),
    ];
    #[cfg(target_os = "windows")]
    let paths = [("C:/Windows/Fonts/segoeui.ttf", false), ("C:/Windows/Fonts/segoeuib.ttf", true)];
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    let paths = [
        ("/usr/share/fonts/truetype/liberation2/LiberationSans-Regular.ttf", false),
        ("/usr/share/fonts/truetype/liberation2/LiberationSans-Bold.ttf", true),
    ];
    let mut fonts = egui::FontDefinitions::default();
    let fallback = fonts.families[&egui::FontFamily::Proportional].clone();
    fonts.families.insert(egui::FontFamily::Name("ui-bold".into()), fallback);
    for (path, bold) in paths {
        if let Ok(bytes) = std::fs::read(path) {
            let name = if bold {
                "host-bold"
            } else {
                "host-regular"
            };
            fonts
                .font_data
                .insert(name.into(), std::sync::Arc::new(egui::FontData::from_owned(bytes)));
            let family = if bold {
                egui::FontFamily::Name("ui-bold".into())
            } else {
                egui::FontFamily::Proportional
            };
            fonts.families.get_mut(&family).unwrap().insert(0, name.into());
        }
    }
    ctx.set_fonts(fonts);
}
pub fn bold(size: f32) -> FontId {
    FontId::new(size, egui::FontFamily::Name("ui-bold".into()))
}
