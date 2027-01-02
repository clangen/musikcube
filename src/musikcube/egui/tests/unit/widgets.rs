/* text already contained by its cell can share the table's GPU clip. */
use crate::widgets::{self, TextEditExt};
use eframe::egui::{self, Color32, FontId, Rect, pos2, vec2};
use std::time::Instant;

#[test]
fn tab_selects_field_contents_but_clicks_place_the_caret() {
    use egui::{Event, Key, Modifiers, PointerButton, TextEdit};

    let ctx = egui::Context::default();
    let mut name = String::from("Björk");
    let mut password = String::from("音楽");
    let mut frame = |events| {
        let mut field = Rect::NOTHING;
        let mut output = ctx.run_ui(
            egui::RawInput {
                events,
                ..Default::default()
            },
            |ui| {
                let first = ui.add(TextEdit::singleline(&mut name).select_on_tab());
                field =
                    ui.add(TextEdit::singleline(&mut password).password(true).select_on_tab()).rect;
                if ctx.cumulative_pass_nr() == 0 {
                    first.request_focus();
                }
            },
        );
        output.textures_delta.clear();
        (name.clone(), password.clone(), field)
    };
    let tab = |modifiers, pressed| Event::Key {
        key: Key::Tab,
        physical_key: None,
        modifiers,
        pressed,
        repeat: false,
    };
    frame(vec![]);
    frame(vec![tab(Modifiers::NONE, true)]);
    frame(vec![tab(Modifiers::NONE, false)]);
    assert_eq!(frame(vec![Event::Text("new".into())]).1, "new");
    frame(vec![tab(Modifiers::SHIFT, true)]);
    frame(vec![tab(Modifiers::SHIFT, false)]);
    let (name, _, field) = frame(vec![Event::Text("local".into())]);
    assert_eq!(name, "local");

    let pos = field.right_center() - vec2(8.0, 0.0);
    let click = |pressed| Event::PointerButton {
        pos,
        button: PointerButton::Primary,
        pressed,
        modifiers: Modifiers::NONE,
    };
    frame(vec![Event::PointerMoved(pos)]);
    frame(vec![click(true)]);
    frame(vec![click(false)]);
    assert_eq!(frame(vec![Event::Text("!".into())]).1, "new!");
}

fn text_frame(ctx: &egui::Context) -> egui::FullOutput {
    let mut output = ctx.run_ui(
        egui::RawInput {
            screen_rect: Some(Rect::from_min_size(pos2(0.0, 0.0), vec2(1200.0, 800.0))),
            ..Default::default()
        },
        |ui| {
            for row in 0..20 {
                for column in 0..4 {
                    widgets::clipped_text_font(
                        ui.painter(),
                        Rect::from_min_size(
                            pos2(20.0 + column as f32 * 280.0, 20.0 + row as f32 * 30.0),
                            vec2(260.0, 30.0),
                        ),
                        "Cached track metadata",
                        Color32::WHITE,
                        FontId::proportional(13.0),
                        false,
                    );
                }
            }
        },
    );
    /* no GPU backend consumes atlas uploads in these headless tests. */
    output.textures_delta.clear();
    output
}

#[test]
fn contained_table_text_shares_a_single_draw_batch() {
    let ctx = egui::Context::default();
    let output = text_frame(&ctx);
    let primitives = ctx.tessellate(output.shapes, output.pixels_per_point);
    assert_eq!(primitives.len(), 1, "cell clips must not split contained text into separate draws");
}

#[test]
#[ignore = "manual Release rendering benchmark"]
fn table_render_benchmark() {
    let ctx = egui::Context::default();
    for _ in 0..20 {
        let output = text_frame(&ctx);
        std::hint::black_box(ctx.tessellate(output.shapes, output.pixels_per_point));
    }
    let start = Instant::now();
    let mut batches = 0;
    for _ in 0..2000 {
        let output = text_frame(&ctx);
        batches += ctx.tessellate(output.shapes, output.pixels_per_point).len();
    }
    eprintln!("2000 table frames: {:?}; {} draw batches/frame", start.elapsed(), batches / 2000);
}

#[test]
fn text_keeps_cell_clipping_when_glyphs_cross_an_edge() {
    let ctx = egui::Context::default();
    let cell = Rect::from_min_size(pos2(20.25, 20.25), vec2(50.0, 4.0));
    let mut output = ctx.run_ui(egui::RawInput::default(), |ui| {
        assert!(widgets::clipped_text_font(
            ui.painter(),
            cell,
            "A title much wider than the cell",
            Color32::WHITE,
            FontId::proportional(13.0),
            false,
        ));
    });
    output.textures_delta.clear();
    let text =
        output.shapes.iter().find(|shape| matches!(shape.shape, egui::Shape::Text(_))).unwrap();
    assert_eq!(text.clip_rect, cell);
}

#[test]
fn older_appearance_files_keep_the_palette_and_leave_transport_controls_on_the_left() {
    use crate::appearance::Appearance;
    assert!(!Appearance::default().flip_transport_controls);
    for saved in [r#"{"mode":"Gruvbox"}"#, r#"{"mode":"Gruvbox","glass":false}"#] {
        let appearance: Appearance = serde_json::from_str(saved).unwrap();
        let saved = serde_json::to_value(appearance).unwrap();
        assert_eq!(saved["mode"], "Gruvbox");
        assert_eq!(saved["flip_transport_controls"], false);
        assert_eq!(saved["peak_meter_colors"], true);
        assert!(saved.get("glass").is_none());
        #[cfg(windows)]
        assert_eq!(saved["acrylic_panels"], true);
    }
}

#[cfg(target_os = "linux")]
#[test]
fn background_blur_is_opt_in_and_persists() {
    use crate::appearance::Appearance;

    let mut appearance: Appearance = serde_json::from_str(r#"{"mode":"System"}"#).unwrap();
    assert!(!appearance.blur_background);
    appearance.blur_background = true;

    let saved = serde_json::to_vec(&appearance).unwrap();
    assert!(serde_json::from_slice::<Appearance>(&saved).unwrap().blur_background);
}

#[test]
fn light_transport_keeps_dark_icons_on_highlighted_buttons() {
    use crate::appearance::{Appearance, ThemeMode};
    let ctx = egui::Context::default();
    ctx.set_zoom_factor(1.5);
    Appearance {
        mode: ThemeMode::Light,
        ..Default::default()
    }
    .apply(&ctx);
    let colors = widgets::palette(&ctx);
    let mut output = ctx.run_ui(egui::RawInput::default(), |ui| {
        for icon in [widgets::Icon::Play, widgets::Icon::Shuffle] {
            widgets::icon_button_size(ui, icon, "Button", true, vec2(40., 24.));
        }
    });
    output.textures_delta.clear();
    let mut icons = 0;
    let mut fills = 0;
    for shape in output.shapes {
        match shape.shape {
            egui::Shape::Mesh(mesh) => {
                assert!(mesh.vertices.iter().all(|v| v.color == colors.text));
                icons += 1;
            }
            egui::Shape::Rect(rect) if rect.fill == colors.line => {
                assert_eq!(rect.stroke.color, colors.outline);
                assert!((rect.stroke.width * output.pixels_per_point - 1.0).abs() < 0.001);
                fills += 1;
            }
            _ => {}
        }
    }
    assert_eq!((icons, fills), (2, 2));
}

#[test]
fn list_colors_match_desktop_themes() {
    let ctx = egui::Context::default();
    for (mode, theme) in [
        ("Light", include_str!("../../../shared/themes/light/theme.json")),
        ("Dark", include_str!("../../../shared/themes/dark/theme.json")),
        ("Gruvbox", include_str!("../../../shared/themes/gruvbox/theme.json")),
    ] {
        let appearance: crate::appearance::Appearance =
            serde_json::from_value(serde_json::json!({"mode": mode})).unwrap();
        appearance.apply(&ctx);
        let colors = widgets::palette(&ctx);
        let reference: serde_json::Value = serde_json::from_str(theme).unwrap();
        let expected =
            |key: &str| Color32::from_hex(reference["colors"][key].as_str().unwrap()).unwrap();
        assert_eq!(colors.selected, expected("selection"), "{mode} selection");
        assert_eq!(colors.playing, expected("playing"), "{mode} playback");
        assert_eq!(colors.selection_text, expected("selectionText"), "{mode} selection text");
        assert_eq!(colors.playing_text, expected("playingText"), "{mode} playback text");
    }
}
