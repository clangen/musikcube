/* drive egui's native end-of-frame shortcuts without an audio runtime or window
server. this guards against theme changes accidentally disabling global zoom. */
use crate::{geometry::Transport, widgets};
use eframe::egui::{self, Event, Key, Modifiers, Rect, Vec2};

#[test]
fn spectrum_segments_fit_at_fractional_zoom() {
    for scale in [0.75, 0.8, 0.9, 1.0, 1.25, 1.5, 1.75, 2.0, 2.25] {
        let rect = Rect::from_min_size(egui::pos2(0.0, 9.3), egui::vec2(320.0, 26.0));
        let rows = crate::geometry::spectrum_rows(rect, scale);
        let pixel = |y: f32| (y * scale).round() as i32;
        let height = pixel(rows[0].end) - pixel(rows[0].start);
        let gap = pixel(rows[0].start) - pixel(rows[1].end);
        assert!(height > 0 && gap > 0);
        for row in &rows {
            assert_eq!(pixel(row.end) - pixel(row.start), height);
        }
        for pair in rows.windows(2) {
            assert_eq!(pixel(pair[0].start) - pixel(pair[1].end), gap);
        }
        let top = pixel(rows.last().unwrap().start) - pixel(rect.top());
        let bottom = pixel(rect.bottom()) - pixel(rows[0].end);
        assert!(top >= 0 && bottom >= 0 && (top - bottom).abs() <= 1);
    }
}

/* emulate winit's logical viewport and native display density. applying a new
zoom factor changes the next pass's content rectangle and pixels-per-point. */
fn frame(ctx: &egui::Context, events: Vec<Event>, window: Vec2) -> Rect {
    let mut input = egui::RawInput {
        screen_rect: Some(Rect::from_min_size(egui::Pos2::ZERO, window / ctx.zoom_factor())),
        events,
        ..Default::default()
    };
    input.viewports.get_mut(&egui::ViewportId::ROOT).unwrap().native_pixels_per_point = Some(2.0);
    let mut content = Rect::NOTHING;
    let mut output = ctx.run_ui(input, |ui| {
        content = ui.max_rect();
        ui.label("musikcube");
    });
    assert!((output.pixels_per_point - ctx.zoom_factor() * 2.0).abs() < 0.001);
    /* headless tests have no renderer to upload the font texture. */
    output.textures_delta.clear();
    content
}

/* include modifier transitions and key release, rather than directly invoking
set_zoom_factor, to exercise the same framework path as a desktop shortcut. */
fn shortcut(ctx: &egui::Context, key: Key, shift: bool, window: Vec2) -> Rect {
    let modifiers = Modifiers {
        command: true,
        mac_cmd: cfg!(target_os = "macos"),
        ctrl: !cfg!(target_os = "macos"),
        shift,
        ..Modifiers::NONE
    };
    frame(
        ctx,
        vec![
            Event::ModifiersChanged(modifiers),
            Event::Key {
                key,
                physical_key: None,
                pressed: true,
                repeat: false,
                modifiers,
            },
        ],
        window,
    );
    frame(
        ctx,
        vec![
            Event::Key {
                key,
                physical_key: None,
                pressed: false,
                repeat: false,
                modifiers,
            },
            Event::ModifiersChanged(Modifiers::NONE),
        ],
        window,
    )
}

#[test]
fn native_command_zoom_scales_layout_and_resets() {
    /* both shifted Plus and unshifted Equals must enlarge real layout. Minus
    reverses it, while Num0 recovers the original viewport and display density. */
    for window in [egui::vec2(1222.0, 780.0), egui::vec2(800.0, 490.0)] {
        let ctx = egui::Context::default();
        widgets::theme(&ctx);
        let original = frame(&ctx, vec![], window);
        for (key, shift) in [(Key::Plus, true), (Key::Equals, false)] {
            let enlarged = shortcut(&ctx, key, shift, window);
            assert!((ctx.zoom_factor() - 1.1).abs() < 0.001);
            assert!(enlarged.width() < original.width());
            assert!(enlarged.height() < original.height());
            for flipped in [false, true] {
                let transport = Transport::new(enlarged, 1.0, flipped);
                assert!(transport.buttons.contains_rect(transport.button(1, 3)));
                assert!(transport.artwork.right() < transport.metadata.left());
                assert!(transport.metadata.right() < transport.volume.left());
                assert!(transport.volume.bottom() <= transport.seek.top());
            }
            shortcut(&ctx, Key::Minus, false, window);
            assert!((ctx.zoom_factor() - 1.0).abs() < 0.001);
        }
        shortcut(&ctx, Key::Equals, false, window);
        let reset = shortcut(&ctx, Key::Num0, false, window);
        assert_eq!(ctx.zoom_factor(), 1.0);
        assert!((reset.size() - original.size()).length() < 0.01);
    }
}

#[test]
fn native_zoom_limits_always_allow_command_zero_recovery() {
    /* retain the framework's finite bounds, including recovery after a user
    repeatedly enlarged the interface beyond the window's useful layout size. */
    let ctx = egui::Context::default();
    widgets::theme(&ctx);
    let window = egui::vec2(800.0, 490.0);
    for (limit, key) in [(5.0, Key::Plus), (0.2, Key::Minus)] {
        ctx.set_zoom_factor(limit);
        frame(&ctx, vec![], window);
        shortcut(&ctx, key, false, window);
        assert_eq!(ctx.zoom_factor(), limit);
        let restored = shortcut(&ctx, Key::Num0, false, window);
        assert_eq!(ctx.zoom_factor(), 1.0);
        assert!((restored.size() - window).length() < 0.01);
    }
}
