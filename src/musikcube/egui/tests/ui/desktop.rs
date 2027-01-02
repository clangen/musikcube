/* exercise the actual renderer with pointer/keyboard events. no window server,
GPU screenshot comparison, or timing-dependent OS input injection is required. */
use crate::{
    browser::{Browser, Screen},
    libraries::LOCAL,
    model::Page,
    musikcore::Result,
};
use eframe::egui::{self, Color32, Event, Modifiers, PointerButton, Pos2, Rect, Shape, Vec2};
use std::{
    path::Path,
    sync::mpsc,
    time::{Duration, Instant},
};

struct Driver {
    app: Browser,
    repaints: mpsc::Receiver<()>,
    ctx: egui::Context,
    time: f64,
    output: egui::FullOutput,
    size: Vec2,
}
impl Driver {
    /* give every frame a deterministic input time. */
    fn frame(&mut self, mut events: Vec<Event>) {
        let modifiers = events.iter().find_map(|event| {
            if let Event::Key {
                modifiers,
                ..
            } = event
            {
                Some(*modifiers)
            } else {
                None
            }
        });
        if let Some(modifiers) = modifiers {
            events.insert(0, Event::ModifiersChanged(modifiers));
        }
        self.output.textures_delta.clear();
        self.time += 0.05;
        self.output = self.ctx.run_ui(
            egui::RawInput {
                screen_rect: Some(Rect::from_min_size(Pos2::ZERO, self.size)),
                time: Some(self.time),
                events,
                ..Default::default()
            },
            |ui| {
                let mut frame = eframe::Frame::_new_kittest();
                eframe::App::logic(&mut self.app, ui.ctx(), &mut frame);
                eframe::App::ui(&mut self.app, ui, &mut frame);
            },
        );
    }
    /* inspect the actual panel outline rather than a separately computed color. */
    fn category_border(&self, color: Color32) -> bool {
        self.output.shapes.iter().any(|shape| {
            matches!(&shape.shape, Shape::Rect(rect) if rect.stroke.color == color
                && rect.stroke.width == 2.0 && rect.rect.width() > 100.0
                && rect.rect.height() > 60.0)
        })
    }
    /* find painted text so interactions use actual layout rather than hardcoded coordinates. */
    fn text(&self, name: &str) -> Option<(Rect, Color32)> {
        fn find(shape: &Shape, name: &str) -> Option<(Rect, Color32)> {
            match shape {
                Shape::Text(text) if text.galley.job.text == name => {
                    // The text origin is the alignment anchor, which can be the center.
                    Some((text.galley.rect.translate(text.pos.to_vec2()), text.fallback_color))
                }
                Shape::Vec(shapes) => shapes.iter().find_map(|shape| find(shape, name)),
                _ => None,
            }
        }
        self.output.shapes.iter().find_map(|shape| find(&shape.shape, name))
    }
    fn icon_center(&self, icon: crate::icons::Icon) -> Result<Pos2> {
        let name = format!("fluent-{icon:?}");
        let textures = self.ctx.tex_manager();
        let point = self.output.shapes.iter().find_map(|shape| {
            if let Shape::Mesh(mesh) = &shape.shape
                && textures.read().meta(mesh.texture_id)?.name == name
            {
                return Some(mesh.calc_bounds().center());
            }
            None
        });
        point.ok_or_else(|| format!("Missing {name}"))
    }
    fn click_icon(&mut self, icon: crate::icons::Icon) -> Result<()> {
        self.click_at(self.icon_center(icon)?, PointerButton::Primary);
        Ok(())
    }

    fn choose_playlist_type(&mut self, name: &str) -> Result<()> {
        let add = self
            .ctx
            .read_response(egui::Id::unique("new-playlist"))
            .ok_or("Missing playlist button")?;
        self.click_at(add.rect.center(), PointerButton::Primary);
        self.until("playlist menu", |d| {
            d.text("Regular playlist").is_some() && d.text("Smart playlist").is_some()
        })?;
        self.click(name)
    }

    /* target the center of a visible label, failing clearly if it disappeared. */
    fn point(&self, name: &str) -> Result<Pos2> {
        self.text(name)
            .map(|(rect, _)| rect.center())
            .ok_or_else(|| format!("UI text missing: {name}"))
    }
    /* the shared modal uses its previous size for the first frame.
    wait for the actual controls to settle before clicking them. */
    fn centered_dialog(&self, title: &str, action: &str) -> bool {
        let (Ok(top), Ok(bottom)) = (self.point(title), self.point(action)) else {
            return false;
        };
        ((top.y + bottom.y) / 2. - self.ctx.content_rect().center().y).abs() < 6.
    }
    /* separate pointer press/release frames to exercise focus and drag arbitration. */
    fn click_at(&mut self, pos: Pos2, button: PointerButton) {
        self.frame(vec![Event::PointerMoved(pos)]);
        self.frame(vec![Event::PointerButton {
            pos,
            button,
            pressed: true,
            modifiers: Modifiers::NONE,
        }]);
        self.frame(vec![Event::PointerButton {
            pos,
            button,
            pressed: false,
            modifiers: Modifiers::NONE,
        }]);
    }
    /* activate the real control associated with a painted label. */
    fn click(&mut self, name: &str) -> Result<()> {
        let point = self.point(name)?;
        self.click_at(point, PointerButton::Primary);
        Ok(())
    }
    fn modified_click(&mut self, name: &str, modifiers: Modifiers) -> Result<()> {
        let pos = self.point(name)?;
        self.frame(vec![Event::ModifiersChanged(modifiers), Event::PointerMoved(pos)]);
        for pressed in [true, false] {
            self.frame(vec![
                Event::ModifiersChanged(modifiers),
                Event::PointerButton {
                    pos,
                    button: PointerButton::Primary,
                    pressed,
                    modifiers,
                },
            ]);
        }
        self.frame(vec![Event::ModifiersChanged(Modifiers::NONE)]);
        Ok(())
    }
    /* release each key explicitly so later frames do not inherit held input. */
    fn key(&mut self, key: egui::Key) {
        self.frame(vec![Event::Key {
            key,
            physical_key: None,
            pressed: true,
            repeat: false,
            modifiers: Modifiers::NONE,
        }]);
        self.frame(vec![Event::Key {
            key,
            physical_key: None,
            pressed: false,
            repeat: false,
            modifiers: Modifiers::NONE,
        }]);
    }
    /* shortcuts publish modifier changes before the key event, as winit does. */
    fn command(&mut self, key: egui::Key) {
        let modifiers = Modifiers {
            command: true,
            mac_cmd: cfg!(target_os = "macos"),
            ctrl: !cfg!(target_os = "macos"),
            ..Modifiers::NONE
        };
        self.frame(vec![Event::Key {
            key,
            physical_key: None,
            pressed: true,
            repeat: false,
            modifiers,
        }]);
        self.frame(vec![Event::Key {
            key,
            physical_key: None,
            pressed: false,
            repeat: false,
            modifiers,
        }]);
    }
    /* crossing the drag threshold on its own frame exercises payload creation
    and release rather than calling the reorder model directly. */
    fn begin_drag(&mut self, from: Pos2, to: Pos2) {
        self.frame(vec![Event::PointerMoved(from)]);
        self.frame(vec![Event::PointerButton {
            pos: from,
            button: PointerButton::Primary,
            pressed: true,
            modifiers: Modifiers::NONE,
        }]);
        self.frame(vec![Event::PointerMoved(from + egui::vec2(12.0, 12.0))]);
        self.frame(vec![Event::PointerMoved(to)]);
        self.frame(vec![]);
    }
    fn release_drag(&mut self, to: Pos2) {
        self.frame(vec![Event::PointerButton {
            pos: to,
            button: PointerButton::Primary,
            pressed: false,
            modifiers: Modifiers::NONE,
        }]);
        self.frame(vec![]);
    }
    fn drag(&mut self, from: Pos2, to: Pos2) {
        self.begin_drag(from, to);
        self.release_drag(to);
    }
    /* only draw when egui requests a frame. a scheduled repaint (such as
    the search debounce) can be brought forward by an SDK notification. */
    fn wait_for_repaint(&self, delay: Duration) {
        if delay == Duration::MAX {
            self.repaints.recv().expect("egui repaint observer");
        } else if !delay.is_zero() {
            let _ = self.repaints.recv_timeout(delay);
        }
    }

    fn until(&mut self, label: &str, predicate: impl Fn(&Self) -> bool) -> Result<()> {
        eprintln!("waiting for {label}");
        loop {
            self.frame(vec![]);
            if predicate(self) {
                return Ok(());
            }
            if let Some(error) = self.app.library.notice.as_ref().filter(|n| n.error) {
                return Err(format!("{label}: {}", error.text));
            }
            self.wait_for_repaint(
                self.output.viewport_output[&egui::ViewportId::ROOT].repaint_delay,
            );
        }
    }
}
/* headless rendering intentionally consumes no GPU texture uploads. */
impl Drop for Driver {
    fn drop(&mut self) {
        self.output.textures_delta.clear();
    }
}
/* painted state must communicate selection independently from current playback. */
fn fill_at(driver: &Driver, point: Pos2, color: Color32) -> Option<Rect> {
    fn find(shape: &Shape, point: Pos2, color: Color32) -> Option<Rect> {
        match shape {
            Shape::Rect(shape) if shape.fill == color && shape.rect.contains(point) => {
                Some(shape.rect)
            }
            Shape::Vec(shapes) => shapes.iter().rev().find_map(|shape| find(shape, point, color)),
            _ => None,
        }
    }
    // A modal can share a fill color with the sidebar behind it.
    driver.output.shapes.iter().rev().find_map(|shape| find(&shape.shape, point, color))
}
fn sidebar_pill(d: &Driver, point: Pos2) -> Option<(Rect, egui::CornerRadius, Color32)> {
    d.output.shapes.iter().find_map(|shape| match &shape.shape {
        Shape::Rect(r) if r.rect.contains(point) && r.rect.height() < 40. && r.fill.a() > 0 => {
            Some((r.rect, r.corner_radius, r.fill))
        }
        _ => None,
    })
}

fn assert_row_font(driver: &Driver, row: Rect, expected: egui::FontId) {
    let mut found = false;
    for shape in &driver.output.shapes {
        if let Shape::Text(text) = &shape.shape
            && row.contains(text.pos + text.galley.size() * 0.5)
        {
            found = true;
            let job = &text.galley.job;
            assert_eq!(job.sections[0].format.font_id, expected, "{}", job.text);
        }
    }
    assert!(found, "Missing row text in {row:?}");
}

/* verify whole desktop interactions using an already indexed isolated fixture. */
pub fn run(plugins: &Path) -> Result<()> {
    if std::env::var_os("XDG_CONFIG_HOME").is_none() {
        return Err("UI checks require an isolated XDG_CONFIG_HOME.".into());
    }
    let ctx = egui::Context::default();
    /* coalesce immediate requests, including those received between a
    predicate check and a wait. minimized windows never run a paint pass. */
    let (wake, repaints) = mpsc::sync_channel(1);
    ctx.set_repaint_observer(move |request| {
        if request.delay.is_zero() {
            let _ = wake.try_send(());
        }
    });
    ctx.set_zoom_factor(0.9);
    let app = Browser::new(&ctx, plugins, Screen::Library, None, None, false)?;
    let mut d = Driver {
        app,
        repaints,
        ctx,
        time: 0.0,
        output: Default::default(),
        size: egui::vec2(1222.0, 780.0),
    };
    d.until("visible library", |d| d.app.library.count() == 72 && d.app.library.row(0).is_some())?;
    let search = d.point("Search...")?;
    let colors = crate::appearance::palette(&d.ctx);
    let (selected, radius, _) =
        sidebar_pill(&d, d.point("All tracks")?).ok_or("Missing selection")?;
    let queue = d.point("Now Playing")?;
    assert_eq!(selected.height(), crate::model::ROW_HEIGHT, "sidebar and list row heights");
    assert!((d.point("Library")?.y - d.point("Genres")?.y).abs() <= 1.);
    let step = search.y - queue.y;
    assert!(step > selected.height() && (queue.y - selected.center().y - step).abs() <= 1.);
    assert!(d.point("Browse by source")?.y - search.y > step);
    d.frame(vec![Event::PointerMoved(queue)]);
    d.until("sidebar hover matches selection", |d| {
        sidebar_pill(d, queue).is_some_and(|(rect, corners, fill)| {
            rect.size() == selected.size()
                && corners == radius
                && fill == colors.text.gamma_multiply(0.04)
        })
    })?;
    assert!(sidebar_pill(&d, search).is_none(), "idle search should be a plain row");
    d.frame(vec![Event::PointerMoved(search)]);
    d.until("search hover", |d| {
        sidebar_pill(d, search).is_some_and(|(_, _, fill)| fill == colors.text.gamma_multiply(0.04))
    })?;
    let (hover, corners, _) = sidebar_pill(&d, search).unwrap();
    assert_eq!(hover.size(), selected.size());
    assert_eq!(corners, egui::CornerRadius::same(9));
    /* the line box includes room for descenders. check the visible glyphs
    after pixel snapping at the desktop's default zoom. */
    let check_search_text = |d: &Driver, label: &str| {
        let scale = d.output.pixels_per_point;
        let text = d
            .output
            .shapes
            .iter()
            .find_map(|shape| match &shape.shape {
                Shape::Text(t) if t.galley.job.text == label && hover.contains(t.pos) => Some(t),
                _ => None,
            })
            .expect("search text");
        let center = (text.pos.y * scale).round() + text.galley.mesh_bounds.center().y * scale;
        let offset = center - hover.center().y * scale;
        assert!(offset.abs() <= 1., "{label} is {offset} pixels off center");
    };
    check_search_text(&d, "Search...");
    d.click_at(hover.left_center() + egui::vec2(15., 0.), PointerButton::Primary);
    assert!(
        d.ctx.memory(|m| m.has_focus(egui::Id::unique("library-search"))),
        "clicking the magnifier focuses search"
    );
    d.frame(vec![Event::Text("Test 002".into())]);
    d.until("typed query", |d| d.text("Test 002").is_some())?;
    check_search_text(&d, "Test 002");
    let (editing, _, fill) = sidebar_pill(&d, search).ok_or("Missing focused search pill")?;
    assert_eq!(editing, hover);
    assert!(fill.a() > 128);
    d.key(egui::Key::Enter);
    assert!(!d.ctx.memory(|m| m.has_focus(egui::Id::unique("library-search"))));
    let accepted = if d.ctx.theme() == egui::Theme::Dark {
        colors.muted
    } else {
        Color32::WHITE
    };
    assert_eq!(sidebar_pill(&d, search), Some((hover, corners, accepted.gamma_multiply(0.5))));
    check_search_text(&d, "Test 002");
    d.ctx.set_zoom_factor(1.0);
    d.frame(vec![Event::PointerGone]);
    d.command(egui::Key::F);
    d.key(egui::Key::Escape);
    d.until("source list", |d| !d.app.library.browse.sources_loading)?;
    let search = d.point("Search...")?;
    assert!(
        search.y > d.point("Local")?.y
            && search.y < d.point("Browse by source")?.y
            && search.x < 220.
    );
    d.until("visible source", |d| d.text("Music files").is_some())?;
    d.click("Music files")?;
    d.until("Files scope", |d| {
        d.app.library.browse.source.as_ref().is_some_and(|id| id.as_raw() == 0)
            && !d.app.library.browse.searching
            && !d.app.library.browse.sources_loading
            && d.app.library.count() == 72
            && d.app.library.row(0).is_some()
    })?;
    d.click("Music files")?;
    d.click("All tracks")?;
    d.until("all sources scope", |d| {
        d.app.library.browse.source.is_none()
            && !d.app.library.browse.searching
            && d.app.library.count() == 72
            && d.app.library.row(0).is_some()
    })?;
    println!(
        "ok: source selector sits below the sidebar search and filters through real UI clicks"
    );
    sidebar_checks(&mut d)?;
    smart_playlist_checks(&mut d)?;
    playlist_drop_checks(&mut d)?;
    library_action_checks(&mut d)?;
    let title = d.app.library.row(0).unwrap().title.clone();
    let genres = d.point("Genres")?;
    let artists = d.point("Artists")?;
    let albums = d.point("Albums")?;
    assert!(genres.x < artists.x && artists.x < albums.x);
    assert!((genres.y - artists.y).abs() < 2.0 && (artists.y - albums.y).abs() < 2.0);
    assert!(d.point("All tracks")?.x < genres.x + 80.0);
    println!("ok: three vertical categories beside library navigation");

    // Light every band without requiring audio output from the fixture.
    d.app.spectrum.levels.fill(1.0);
    d.app.spectrum_at = Instant::now();
    d.frame(vec![]);
    let summary = d.point(&d.app.track_summary())?;
    let colors = crate::appearance::palette(&d.ctx);
    for color in [colors.accent, colors.amber, colors.red] {
        let lit = |tint| {
            d.output.shapes.iter().any(|shape| {
                matches!(&shape.shape, Shape::Rect(bar) if bar.fill == tint
                && (bar.rect.center().y - summary.y).abs() < 13.0)
            })
        };
        assert!(lit(color) && lit(color.gamma_multiply(0.32)));
    }
    d.app.spectrum.levels.fill(0.0);

    /* header labels use the full control width. the hover background must
    cover those same bounds so the text cannot extend past an inset highlight,
    including when the window narrows or the UI is zoomed. */
    for (width, zoom) in [(1222.0, 1.0), (800.0, 1.0), (1222.0, 1.5)] {
        d.size.x = width;
        d.ctx.set_zoom_factor(zoom);
        /* hit testing uses the preceding pass; settle resized geometry before
        placing the pointer using the control's newly painted bounds. */
        d.frame(vec![]);
        d.frame(vec![]);
        let summary = d.point(&d.app.track_summary())?;
        let header = fill_at(&d, d.point("Title")?, crate::appearance::palette(&d.ctx).tile)
            .ok_or("Missing track header")?;
        assert!((summary.x - header.center().x).abs() < 2.0, "Summary should center over tracks");
        assert!((header.top() - summary.y - 18.0).abs() < 2.0, "Summary should sit in the meter");
        for label in ["Title", "Artist", "Album", "Time"] {
            let id = egui::Id::unique(("column", label));
            let point = d.point(label)?;
            d.frame(vec![Event::PointerMoved(point)]);
            d.frame(vec![Event::PointerMoved(point)]);
            let control = d.ctx.read_response(id).ok_or("Column header control missing")?.rect;
            let background =
                fill_at(&d, point, crate::appearance::palette(&d.ctx).text.gamma_multiply(0.07))
                    .ok_or_else(|| format!("{label} hover missing at width={width} zoom={zoom}"))?;
            let (text, _) = d.text(label).ok_or("Column header text missing")?;
            assert_eq!(background, control, "{label} highlight does not cover its control");
            assert!(background.contains_rect(text), "{label} text extends beyond its highlight");
            assert!(
                text.left() - background.left() >= 3.9,
                "{label} needs horizontal breathing room"
            );
            assert!(background.right() - text.right() >= 3.9, "{label} needs trailing padding");
            if label == "Time" {
                let duration = crate::model::time(d.app.library.row(0).unwrap().duration);
                let (value, _) = d.text(&duration).ok_or("Missing track duration")?;
                assert!(
                    (text.right() - value.right()).abs() < 0.1,
                    "Time heading and duration need the same right edge at {width} {zoom} {text:?} {value:?}"
                );
            }
        }
    }
    d.ctx.set_zoom_factor(1.0);
    d.size.x = 1222.0;
    d.frame(vec![Event::PointerGone]);
    println!(
        "ok: column header hover fills its control and contains text at narrow and zoomed sizes"
    );

    /* resizing must preserve already loaded content on intermediate frames. */
    for width in [1000.0, 810.0, 800.0, 1100.0, 1222.0] {
        d.size.x = width;
        d.frame(vec![]);
        assert_eq!(d.app.library.row(0).unwrap().title, title);
        let (rect, _) = d.text(&title).ok_or("Track vanished while resizing")?;
        assert!(rect.left() >= 140.0 && rect.right() <= d.size.x);
    }
    println!("ok: loaded rows remain visible throughout window resizing");

    /* a single click selects; Enter activates exactly that selected result row. */
    let point = d.point(&title)?;
    d.click_at(point, PointerButton::Primary);
    assert_ne!(
        d.app.library.playback_state.transport_state,
        ::musikcore::PlaybackTransportState::Playing
    );
    d.key(egui::Key::ArrowDown);
    d.key(egui::Key::Enter);
    d.until("keyboard starts second track", |d| {
        d.app.library.playback_state.transport_state == ::musikcore::PlaybackTransportState::Playing
    })?;
    assert_eq!(d.app.library.playing.id, d.app.library.ids()[1]);
    println!("ok: click selects; arrow and Enter play the selected row");
    d.frame(vec![]);
    let second_title = d.app.library.row(1).unwrap().title.clone();
    let second = d.point(&second_title)?;
    let colors = crate::appearance::palette(&d.ctx);
    let playing = fill_at(&d, second, colors.playing).ok_or("Playing highlight missing")?;
    assert!(d.output.shapes.iter().any(|shape| matches!(&shape.shape, Shape::Rect(row)
        if row.rect == playing && row.stroke.color == colors.playing_text && row.stroke.width == 1.)));
    assert_eq!(d.text(&second_title).unwrap().1, colors.playing_text);
    d.click_at(point, PointerButton::Primary);
    d.frame(vec![]);
    let selected = fill_at(&d, point, colors.selected).ok_or("Selection highlight missing")?;
    assert!(fill_at(&d, point, colors.playing).is_none());
    assert!(fill_at(&d, second, colors.selected).is_none());
    assert_eq!(d.text(&title).unwrap().1, colors.selection_text);
    assert_eq!(fill_at(&d, second, colors.playing), Some(playing));
    assert_row_font(&d, selected, egui::FontId::proportional(13.));
    assert_row_font(&d, playing, crate::widgets::bold(13.));
    let track = &d.app.library.playing;
    for label in
        ["All genres", "All artists", "All albums", &track.genre, &track.artist, &track.album]
    {
        assert_row_font(
            &d,
            d.text(label).ok_or("Missing category row")?.0,
            crate::widgets::bold(13.),
        );
    }
    println!("ok: selected and playing list colors, font weights and combined selection outline");

    /* opening the context menu must not activate the hovered row. */
    d.click_at(point, PointerButton::Secondary);
    d.frame(vec![]);
    assert!(d.text("Play next").is_some() && d.text("Add to playlist").is_some());
    let menu_point = d.point("Add to playlist")?;
    d.frame(vec![Event::PointerMoved(menu_point)]);
    d.frame(vec![Event::PointerMoved(menu_point)]);
    let (label, _) = d.text("Add to playlist").ok_or("Menu label missing")?;
    let hover = fill_at(&d, menu_point, crate::appearance::palette(&d.ctx).line)
        .ok_or("Menu hover missing")?;
    assert!(label.left() - hover.left() >= 11.0 && hover.right() - label.right() >= 11.0);
    d.key(egui::Key::Escape);
    d.click("Now Playing")?;
    d.until("queue view", |d| {
        d.app.library.browse.page == Page::Queue
            && d.app.library.count() == 72
            && d.app.library.row(2).is_some()
    })?;
    assert!(d.text("Genres").is_none());
    println!("ok: context menu actions and queue layout");
    let cached = crate::library::adapter_checks::cached_row(&mut d.app.library, 2);
    let saved = cached.clone();
    cached.unavailable = true;
    cached.library_name = None;
    d.frame(vec![Event::PointerGone]);
    let offline = d.point("offline")?;
    let stripe = fill_at(&d, offline, crate::appearance::palette(&d.ctx).red.gamma_multiply(0.14))
        .ok_or("Missing offline queue tint")?;
    assert!(d.text("Unavailable").is_none() && d.text(&saved.title).is_none());
    let bars: Vec<_> = d
        .output
        .shapes
        .iter()
        .filter_map(|s| {
            if let Shape::Rect(r) = &s.shape
                && r.fill == crate::appearance::palette(&d.ctx).muted.gamma_multiply(0.27)
                && stripe.contains(r.rect.center())
            {
                return Some(r.rect.width());
            }
            None
        })
        .collect();
    assert_eq!(bars.len(), 5);
    assert!(bars.contains(&14.) && bars.contains(&35.));
    d.click_at(offline, PointerButton::Secondary);
    d.frame(vec![]);
    assert!(d.text("Remove from queue").is_some() && d.text("Add to playlist").is_none());
    assert!(d.text("Play next").is_none() && d.text("Add to queue").is_none());
    d.key(egui::Key::Escape);
    *crate::library::adapter_checks::cached_row(&mut d.app.library, 2) = saved;
    d.frame(vec![]);
    assert!(d.text("offline").is_none());
    println!("ok: shaded offline queue rows use placeholders and keep removal available");
    hidden_playback_checks(&mut d)?;
    let before = d.app.library.ids().to_vec();
    let first_title = d.app.library.row(0).unwrap().title.clone();
    let third_title = d.app.library.row(2).unwrap().title.clone();
    let from = d.point(&first_title)?;
    let to = d.point(&third_title)? + egui::vec2(0.0, 6.0);
    d.drag(from, to);
    assert_eq!(&d.app.library.ids()[..3], &[before[1], before[2], before[0]]);
    assert!(!d.app.library.notice.as_ref().is_some_and(|n| n.text == "Playlist updated."));
    println!("ok: pointer drag reorders the exact queue row quietly");

    let add = d
        .ctx
        .read_response(egui::Id::unique("new-tab"))
        .ok_or("Missing new tab button")?
        .rect
        .center();
    let local = d.ctx.read_response(egui::Id::unique(("tab", LOCAL))).ok_or("Missing Local tab")?;
    let screen = d.ctx.content_rect();
    let center_y = (screen.top() + local.rect.bottom()) / 2.;
    let settings = fill_at(
        &d,
        Pos2::new(screen.right() - 20., center_y),
        crate::appearance::palette(&d.ctx).tile,
    )
    .ok_or("Missing settings button")?;
    for y in [settings.center().y, add.y] {
        assert!((y - center_y).abs() < 1., "Toolbar center {y}, tab bar center {center_y}");
    }
    let step = egui::vec2(settings.width() + 5., 0.);
    assert!(
        fill_at(&d, settings.center() - step, crate::appearance::palette(&d.ctx).tile).is_some()
    );
    assert!(
        fill_at(&d, settings.center() - 2. * step, crate::appearance::palette(&d.ctx).tile)
            .is_none()
    );
    /* a native visualizer can take focus. opt in on a desktop with a display. */
    if std::env::var_os("MUSIKCUBE_TEST_VISUALIZER").is_some() {
        let names = d.app.library.core().visualizers().list().map_err(|e| e.to_string())?;
        assert_eq!(names.len(), 1, "The toggle check requires one visualizer");
        for (index, expected) in [true, true, false].into_iter().enumerate() {
            if index == 1 {
                /* close outside the transport while its indicator is still active. */
                d.app.library.core().visualizers().hide().map_err(|e| e.to_string())?;
            }
            d.click_icon(crate::icons::Icon::Monitor)?;
            assert!(d.app.dialogs.open.is_none(), "Single visualizer opened a dialog");
            assert_eq!(
                d.app.library.core().visualizers().is_visible().map_err(|e| e.to_string())?,
                expected
            );
            assert_eq!(d.app.visualizer_active, expected);
        }
        println!("ok: transport toggles {} directly", names[0]);
    }
    d.click_at(settings.center(), PointerButton::Primary);
    d.until("settings menu", |d| d.text("Local Libraries…").is_some())?;
    let locals = d.point("Local Libraries…")?;
    d.frame(vec![Event::PointerMoved(locals)]);
    d.frame(vec![Event::PointerMoved(locals)]);
    let label = d.text("Local Libraries…").unwrap().0;
    let hover = fill_at(&d, locals, crate::appearance::palette(&d.ctx).line)
        .ok_or("Settings hover missing")?;
    assert!(label.left() - hover.left() >= 11.0 && hover.right() - label.right() >= 11.0);
    d.click("Local Libraries…")?;
    d.until("local library editor", |d| d.text("Default local library").is_some())?;
    d.key(egui::Key::Escape);
    d.until("return from local libraries", |d| d.app.dialogs.open.is_none())?;
    for (initial, edited, button) in
        [("1500", "1600", "Cancel"), ("1500", "1600", "Apply"), ("1600", "1500", "Apply")]
    {
        d.click_at(settings.center(), PointerButton::Primary);
        d.until("advanced menu item", |d| d.text("Advanced settings…").is_some())?;
        d.click("Advanced settings…")?;
        d.until("advanced editor", |d| d.text("Crossfade duration (ms)").is_some())?;
        d.frame(vec![]);
        d.click(initial)?;
        d.command(egui::Key::A);
        d.frame(vec![Event::Text(edited.into())]);
        if button == "Cancel" {
            d.click("300")?;
            d.command(egui::Key::A);
            d.frame(vec![Event::Text("1025".into())]);
            d.click("Apply")?;
            d.until("invalid scan interval", |d| {
                d.text("Files per database update must be a whole number from 1 to 1024.").is_some()
            })?;
        }
        d.click(button)?;
        d.until("return from advanced settings", |d| d.app.dialogs.open.is_none())?;
    }
    println!("ok: advanced settings validate the whole draft, cancel and persist on Apply");
    d.click_at(add, PointerButton::Primary);
    d.until("add library menu", |d| {
        d.text("New local library…").is_some() && d.text("New remote library…").is_some()
    })?;
    d.click("New remote library…")?;
    d.until("new remote library", |d| d.centered_dialog("Remote Libraries", "Apply"))?;
    assert!(d.text("WebSocket").is_some() && d.text("Streaming").is_some());
    let password = d.text("Optional").ok_or("Missing password hint")?.0;
    let port = d.text("7905").ok_or("Missing WebSocket port")?.0;
    assert!((password.left() - port.left()).abs() < 1.);
    d.until("connection selection", |d| {
        d.point("localhost")
            .is_ok_and(|p| fill_at(d, p, crate::appearance::palette(&d.ctx).selected).is_some())
    })?;
    let title = d.text("localhost").ok_or("Missing connection title")?.0;
    let selected = fill_at(&d, title.center(), crate::appearance::palette(&d.ctx).selected)
        .ok_or("Missing connection selection")?;
    assert!(selected.left() < title.left() - 22., "Selection excludes the checkbox");
    d.click("Optional")?;
    d.key(egui::Key::Tab);
    d.frame(vec![Event::Text("65536".into())]);
    assert!(d.text("65536").is_some(), "Tab should select the entire WebSocket port");
    d.click("Apply")?;
    d.frame(vec![]);
    assert!(d.text("Enter a host and valid port numbers.").is_some());
    d.click("Remove…")?;
    d.until("unsaved connection prompt", |d| {
        d.text("Discard the settings for this new connection?").is_some()
    })?;
    d.click("Remove")?;
    d.until("empty connections list", |d| d.text("No connections").is_some())?;
    assert!(d.text("Enter a host and valid port numbers.").is_none());
    d.key(egui::Key::Escape);
    d.frame(vec![]);
    assert!(d.text("Remote Libraries").is_none());
    d.click_icon(crate::icons::Icon::Settings)?;
    d.until("server settings menu", |d| d.text("Server settings…").is_some())?;
    d.click("Server settings…")?;
    d.frame(vec![]);
    assert!(d.text("Allow incoming remote connections").is_some());
    d.key(egui::Key::Escape);
    d.frame(vec![]);
    d.click("All tracks")?;
    println!("ok: new tab opens the connection manager and local server settings are separate");

    d.until("restore library", |d| {
        d.app.library.browse.page == Page::Library && !d.app.library.browse.searching
    })?;
    d.click("Electronic")?;
    d.until("category filters tracks", |d| {
        !d.app.library.browse.searching && d.app.library.count() == 24
    })?;
    assert!(d.app.library.ids().iter().all(|id| *id > 0));
    println!("ok: pointer-driven category selection refreshes the result");

    /* later choices narrow downstream lists without rewriting earlier options. */
    d.until("genre choices settle", |d| !d.app.library.categories_loading())?;
    d.click("Artist 002")?;
    d.until("genre then artist", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    assert_eq!(d.app.library.browse.categories[0].choices.len(), 3, "earlier genre list changed");
    assert!(d.category_border(crate::appearance::palette(&d.ctx).accent));
    assert!(d.category_border(crate::appearance::palette(&d.ctx).amber));
    d.click("Artist 002 - Album 01")?;
    d.until("third category", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    assert_eq!(d.app.library.count(), 8);
    assert!(d.category_border(crate::appearance::palette(&d.ctx).red));
    /* replacing the first choice discards dependent choices and their outlines. */
    d.click("Ambient")?;
    d.until("replace first category", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    assert_eq!(d.app.library.count(), 24);
    assert!(d.app.library.browse.categories[1].selected.is_empty());
    assert!(d.app.library.browse.categories[2].selected.is_empty());
    assert!(!d.category_border(crate::appearance::palette(&d.ctx).amber));
    assert!(!d.category_border(crate::appearance::palette(&d.ctx).red));
    d.click("All artists")?;
    d.until("All artists resets the chain", |d| {
        !d.app.library.browse.searching
            && d.app.library.count() == 72
            && d.app.library.browse.categories.iter().all(|category| category.selected.is_empty())
            && !d.app.library.categories_loading()
    })?;
    for color in [
        crate::appearance::palette(&d.ctx).accent,
        crate::appearance::palette(&d.ctx).amber,
        crate::appearance::palette(&d.ctx).red,
    ] {
        assert!(!d.category_border(color), "reset retained a category outline");
    }
    d.click("Artist 002")?;
    d.until("artist first", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    d.click("Electronic")?;
    d.until("artist then genre", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    assert_eq!(d.app.library.browse.categories[1].choices.len(), 3, "earlier artist list changed");
    for reset in ["All genres", "All albums"] {
        d.click(reset)?;
        d.until("All resets every category", |d| {
            !d.app.library.browse.searching
                && d.app.library.count() == 72
                && d.app
                    .library
                    .browse
                    .categories
                    .iter()
                    .all(|category| category.selected.is_empty())
                && !d.app.library.categories_loading()
        })?;
        d.click("Electronic")?;
        d.until("select after reset", |d| {
            !d.app.library.browse.searching && !d.app.library.categories_loading()
        })?;
    }
    d.click("Now Playing")?;
    d.command(egui::Key::F);
    d.frame(vec![Event::Text("toolbar test".into())]);
    d.until("queue search opens library", |d| {
        d.app.library.browse.page == Page::Library && d.app.library.browse.filter == "toolbar test"
    })?;
    d.key(egui::Key::Escape);
    d.until("Escape clears and unfocuses toolbar search", |d| {
        d.app.library.browse.filter.is_empty() && !d.ctx.egui_wants_keyboard_input()
    })?;
    d.command(egui::Key::F);
    d.frame(vec![Event::Text("keep on queue".into())]);
    d.click("Now Playing")?;
    assert_eq!(d.app.library.browse.filter, "keep on queue");
    d.click("All tracks")?;
    assert!(d.app.library.browse.filter.is_empty());
    d.until("library reset", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    d.click("Electronic")?;
    d.until("category selection after navigation", |d| {
        !d.app.library.browse.searching && d.app.library.count() == 24
    })?;
    println!("ok: progressive categories preserve selection order and every All entry resets");
    d.command(egui::Key::F);
    d.frame(vec![Event::Text("no matches for fixture".into())]);
    d.until("typed search", |d| !d.app.library.browse.searching && d.app.library.count() == 0)?;
    assert!(!d.app.library.browse.categories[0].selected.is_empty());
    let (search, _, _) =
        sidebar_pill(&d, d.point("no matches for fixture")?).ok_or("Search geometry missing")?;
    d.click_at(search.right_center() - egui::vec2(13., 0.), PointerButton::Primary);
    d.until("clear search", |d| {
        d.app.library.browse.filter.is_empty()
            && !d.app.library.browse.searching
            && d.app.library.count() == 24
    })?;
    println!("ok: Command/Ctrl+F, text input and clear preserve active categories");
    /* All is a full reset even when text search currently hides every track. */
    d.command(egui::Key::F);
    d.frame(vec![Event::Text("another absent title".into())]);
    d.until("search before full reset", |d| {
        !d.app.library.browse.searching && d.app.library.count() == 0
    })?;
    d.click("All genres")?;
    d.until("All clears text search too", |d| {
        !d.app.library.browse.searching
            && !d.app.library.categories_loading()
            && d.app.library.count() == 72
            && d.app.library.browse.filter.is_empty()
    })?;
    d.click("Electronic")?;
    d.until("restore selected genre", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;

    let divider = d
        .ctx
        .read_response(egui::Id::unique(("column-divider", "#")))
        .ok_or("# resize handle missing")?
        .rect
        .center();
    let before = d.app.cell_rects(egui::Rect::from_min_size(egui::Pos2::ZERO, d.size));
    let order = (d.app.library.browse.order, d.app.library.browse.descending);
    d.drag(divider, divider + egui::vec2(50.0, 0.0));
    let resized = d.app.cell_rects(egui::Rect::from_min_size(egui::Pos2::ZERO, d.size));
    assert!(resized[0].1.width() > before[0].1.width() + 20.0);
    assert!(resized[1].1.width() < before[1].1.width());
    assert_eq!(order, (d.app.library.browse.order, d.app.library.browse.descending));
    let from = d.point("#")?;
    let album = d.ctx.read_response(egui::Id::unique(("column", "Album"))).unwrap().rect;
    let to = egui::pos2(album.right() - 8.0, album.center().y);
    d.begin_drag(from, to);
    let preview_point = to + egui::vec2(16.0, 19.0);
    let preview = fill_at(&d, preview_point, crate::appearance::palette(&d.ctx).tile)
        .ok_or("Dragged heading preview missing beside the pointer")?;
    assert!(preview.left() > to.x && preview.top() > to.y);
    let marker = d.output.shapes.iter().any(|shape| match &shape.shape {
        Shape::LineSegment {
            points,
            stroke,
        } => {
            stroke.color == crate::appearance::palette(&d.ctx).drop_target
                && points[0].x == points[1].x
                && (points[0].x - album.right()).abs() < 12.0
        }
        _ => false,
    });
    assert!(marker, "expected an orange insertion marker after Album");
    d.release_drag(to);
    assert_eq!(
        d.app.columns,
        vec![
            crate::model::Column::Title,
            crate::model::Column::Artist,
            crate::model::Column::Album,
            crate::model::Column::Number,
            crate::model::Column::Time
        ]
    );
    assert!(d.app.library.row(0).is_some());
    let moved = d.app.cell_rects(egui::Rect::from_min_size(egui::Pos2::ZERO, d.size));
    assert!((moved[3].1.width() - resized[0].1.width()).abs() < 0.01);
    println!("ok: dragging headers reorders columns without discarding metadata");

    /* a far-away selected category must be scrolled into view before virtualization,
    since an unrealized row cannot request ScrollIntoView for itself. */
    d.until("settle category lists", |d| !d.app.library.categories_loading())?;
    let actual = std::mem::take(&mut d.app.library.browse.categories[1]);
    d.app.library.browse.categories[1].replace(
        (0..100)
            .map(|i| crate::model::Choice {
                id: i + 1,
                name: format!("Fixture artist {i:03}"),
            })
            .collect(),
    );
    d.app.library.browse.categories[1].selected =
        vec![d.app.library.browse.categories[1].choices[&94].clone()];
    d.app.restore_categories = true;
    d.frame(vec![]);
    d.frame(vec![]);
    assert!(d.text("Fixture artist 094").is_some());
    d.app.library.browse.categories[1] = actual;
    println!("ok: clearing search can reveal an unrealized selected category");

    d.click_icon(crate::icons::Icon::Stop)?;
    d.until("stop before layout checks", |d| {
        d.app.library.playback_state.transport_state == ::musikcore::PlaybackTransportState::Stopped
            && d.text("nothing playing").is_some()
    })?;
    d.size = egui::vec2(800.0, 490.0);
    d.frame(vec![]);
    /* source labels must not wrap and grow beyond the shared button height. */
    for label in ["Local", "Browse by source"] {
        assert!(d.text(label).ok_or("Missing source label")?.0.height() <= 20.0);
    }
    /* every editor must keep its actions reachable at the supported minimum. */
    for name in
        ["locals", "equalizer", "settings", "advanced", "server", "connections", "visualizers"]
    {
        match name {
            "locals" => d.app.dialogs.local_libraries(&mut d.app.library, LOCAL),
            "equalizer" => d.app.dialogs.equalizer(d.app.library.core())?,
            "settings" => d.app.dialogs.settings(d.app.library.core())?,
            "advanced" => d.app.dialogs.advanced(d.app.library.core())?,
            "server" => d.app.dialogs.local_server(&mut d.app.library),
            "connections" => d.app.dialogs.connections(&d.app.library),
            _ => d.app.dialogs.visualizers(vec!["First".into(), "Second".into()]),
        }
        for _ in 0..5 {
            d.frame(vec![]);
        }
        if name == "advanced" {
            let token = d.text("AudD API token for lyrics").ok_or("Missing lyrics token field")?.0;
            assert!(token.bottom() < d.point("Apply")?.y - 30.);
        }
        let action =
            if matches!(name, "locals" | "advanced" | "server" | "connections" | "visualizers") {
                "Cancel"
            } else {
                "Close"
            };
        let rect = d.text(action).ok_or_else(|| format!("Missing {name} footer action"))?.0;
        assert!(
            rect.top() >= 0.0 && rect.bottom() <= d.size.y,
            "{name} footer outside viewport: {rect:?}"
        );
        d.key(egui::Key::Escape);
        d.frame(vec![]);
        assert!(d.app.dialogs.open.is_none());
    }
    println!("ok: all modal actions remain visible at 800x490");

    check_local_tabs(&mut d)?;
    check_tabs(&mut d)?;
    d.until("settle source reset", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;

    /* A long title must leave the credits and volume controls visible. */
    for width in [800.0, 819.0, 820.0, 832.0, 1222.0] {
        d.size = egui::vec2(width, 780.0);
        d.app.library.playing = crate::model::Row {
            id: 1,
            title: "LongTitleWithNoSpaces".repeat(16),
            artist: "An artist with a long name".into(),
            album: "A long album".into(),
            ..Default::default()
        };
        d.app.library.playback_state.transport_state = ::musikcore::PlaybackTransportState::Playing;
        d.app.player_at = Instant::now();
        d.frame(vec![]);
        let volume = d.text("vol:").ok_or("Volume label missing")?.0;
        let credits = d
            .text("by An artist with a long name  from the album A long album")
            .ok_or("Artist and album credits missing")?
            .0;
        let mut found = false;
        for shape in &d.output.shapes {
            if let Shape::Text(text) = &shape.shape
                && text.galley.job.text.contains("LongTitleWithNoSpaces")
            {
                found = true;
                assert_eq!(text.galley.rows.len(), 1);
                assert!(text.pos.x + text.galley.size().x <= shape.clip_rect.right() + 1.0);
                assert!(shape.clip_rect.right() < volume.left());
                assert!(text.pos.y < credits.top());
            }
        }
        assert!(found, "Long metadata was not rendered");
    }
    println!("ok: long titles leave room for credits and volume");
    d.app.library.update_player();
    d.frame(vec![Event::PointerGone]);
    /* worker callbacks can request another frame after shutdown/source changes.
    wait for them to drain rather than assuming ten instantaneous frames suffice. */
    d.until("event-driven idle after outstanding completions", |d| {
        d.output.viewport_output.get(&egui::ViewportId::ROOT).unwrap().repaint_delay
            >= Duration::from_secs(1)
    })?;
    println!("ok: stopped UI returns to event-driven idle");
    for index in 0..250 {
        d.app.library.activity.append(&format!("Diagnostic {index}"));
    }
    d.app
        .library
        .core()
        .log(::musikcore::LogLevel::Warning, "Player", "Check output")
        .map_err(|e| e.to_string())?;
    d.click_icon(crate::icons::Icon::Settings)?;
    d.until("activity menu", |d| d.text("Activity log…").is_some())?;
    d.click("Activity log…")?;
    d.until("latest warning", |d| d.text("Player — Check output").is_some())?;
    assert!(d.text("Diagnostic 0").is_none());
    d.click("Diagnostic 249")?;
    d.frame(vec![Event::Copy]);
    assert!(d.output.platform_output.commands.iter().any(|command|
        matches!(command, egui::OutputCommand::CopyText(text) if text.ends_with("] Diagnostic 249"))));
    d.command(egui::Key::A);
    d.frame(vec![Event::Copy]);
    assert!(d.output.platform_output.commands.iter().any(|command|
        matches!(command, egui::OutputCommand::CopyText(text) if text.contains("] Diagnostic 0\n") && text.contains("Player — Check output"))));
    println!("ok: virtual activity log follows warnings and copies selected or all entries");
    Ok(())
}

/* exercise rejection while hovering and acceptance through real pointer release. */
fn sidebar_checks(d: &mut Driver) -> Result<()> {
    assert!(d.ctx.options(|options| options.theme_preference) == egui::ThemePreference::System);
    d.until("track totals", |d| {
        d.app.library.totals().is_some_and(|(seconds, bytes)| seconds > 0. && bytes > 0)
    })?;
    let first = egui::Id::unique(("navigation", 0_u64)).with(("source", 0_i32));
    let other = d.app.library.browse.sources.iter().find(|s| s.id.as_raw() != 0).unwrap().clone();
    let second = egui::Id::unique(("navigation", 0_u64)).with(("source", other.id.as_raw()));
    let button =
        |d: &Driver, id: egui::Id| d.ctx.read_response(id).expect("sidebar control").rect.center();
    let row = d.point("Music files")?;
    let step = d.point("Now Playing")?.y - d.point("All tracks")?.y;
    let (all_tracks, _, _) =
        sidebar_pill(d, d.point("All tracks")?).ok_or("Missing All tracks pill")?;
    let add = button(d, first.with("add"));
    assert!(d.ctx.read_response(first.with("toggle")).is_none());
    d.click_at(add, PointerButton::Primary);
    d.until("source playlist menu", |d| d.text("Regular playlist").is_some())?;
    d.click("Regular playlist")?;
    d.until("source editor", |d| d.text("Playlist name").is_some())?;
    assert!(d.app.library.browse.source.is_none());
    d.frame(vec![Event::Text("Mix 10".into())]);
    d.key(egui::Key::Enter);
    d.until("source creation", |d| d.app.library.requests_idle() && d.text("Mix 10").is_some())?;
    let files =
        d.app.library.browse.sources.iter().find(|s| s.id.as_raw() == 0).unwrap().id.clone();
    let entry = d.app.library.browse.playlists.iter().find(|p| p.name == "Mix 10").unwrap().clone();
    assert_eq!(entry.source.as_ref(), Some(&files));
    assert!(d.app.library.browse.source.is_none(), "the + action changed selection");
    assert_eq!(button(d, first.with("toggle")), add);
    assert_eq!(add.x - button(d, first.with("add")).x, 22.);
    d.app.library.create_playlist(Some(files), "mix 2", &[], "")?;
    d.until("natural ordering", |d| d.app.library.requests_idle() && d.text("mix 2").is_some())?;
    assert!(d.point("mix 2")?.y < d.point("Mix 10")?.y);
    d.app.library.create_playlist(Some(other.id.clone()), "Other branch", &[], "")?;
    d.until("second branch", |d| {
        d.app.library.requests_idle() && d.ctx.read_response(second.with("toggle")).is_some()
    })?;
    d.click_at(button(d, second.with("toggle")), PointerButton::Primary);
    d.until("both branches", |d| {
        d.app.library.requests_idle() && d.text("Other branch").is_some()
    })?;
    assert_eq!(d.app.library.browse.source.as_ref(), Some(&other.id));
    assert_eq!(d.app.library.browse.expanded.len(), 2);
    d.click_at(row, PointerButton::Primary);
    d.until("Music files collapses", |d| {
        d.text("Mix 10").is_none() && d.app.library.requests_idle()
    })?;
    assert!(d.text("Other branch").is_some());
    d.click("Ambient")?;
    d.until("filtered files", |d| d.app.library.requests_idle() && d.app.library.count() == 24)?;
    let before = d.point("Playlists")?.y;
    d.click_at(add, PointerButton::Primary);
    let during = d.point("Playlists")?.y;
    d.until("branch opens", |d| {
        d.point("Playlists").is_ok_and(|p| (p.y - before - 2. * step).abs() < 1.)
    })?;
    let after = d.point("Playlists")?.y;
    if !d.app.reduced_motion {
        assert!(before < during && during < after, "branch must clip on an intermediate frame");
    }
    assert_eq!(d.app.library.count(), 24);
    assert!(!d.app.library.browse.categories[0].selected.is_empty());
    assert!(d.app.library.requests_idle(), "re-clicking a selected source submitted new work");
    d.click("Now Playing")?;
    d.click("All tracks")?;
    d.until("combined list", |d| d.app.library.requests_idle() && d.app.library.count() == 72)?;
    let copies = |d: &Driver, name: &str| {
        d.output
            .shapes
            .iter()
            .filter_map(|s| match &s.shape {
                Shape::Text(text) if text.galley.job.text == name => Some(text.pos),
                _ => None,
            })
            .collect::<Vec<_>>()
    };
    let positions = copies(d, "Mix 10");
    assert_eq!(positions.len(), 2);
    assert_eq!(positions[0].x - positions[1].x, 12.);
    d.click("Mix 10")?;
    d.until("open nested copy", |d| {
        d.app.library.requests_idle()
            && d.app.library.browse.page == Page::Playlist(entry.id.as_raw())
    })?;
    assert!(d.app.library.browse.nested_playlist);
    d.app.library.rename(entry.id.as_raw(), "Renamed mix")?;
    d.until("rename both copies", |d| {
        d.app.library.requests_idle() && copies(d, "Renamed mix").len() == 2
    })?;
    assert!(d.app.library.browse.nested_playlist);
    let nested = d.point("Renamed mix")?;
    let pill = if d.ctx.theme() == egui::Theme::Light {
        Color32::WHITE.gamma_multiply(0.9)
    } else {
        crate::appearance::palette(&d.ctx).accent.gamma_multiply(0.3)
    };
    d.frame(vec![Event::PointerMoved(nested)]);
    d.until("selected glass pill", |d| fill_at(d, nested, pill).is_some())?;
    let rect = fill_at(d, nested, pill).unwrap();
    assert_eq!(rect.left() - all_tracks.left(), 12.);
    assert_eq!(rect.height(), all_tracks.height());
    let choose_appearance = |d: &mut Driver, name: &str| -> Result<()> {
        d.click_icon(crate::icons::Icon::Settings)?;
        d.until("appearance menu item", |d| d.text("Appearance…").is_some())?;
        d.click("Appearance…")?;
        d.until("appearance dialog", |d| d.centered_dialog("Appearance", "Close"))?;
        assert!(d.text("Glass").is_none());
        assert!(d.text("Blur background").is_none());
        if matches!(name, "Gruvbox" | "System") {
            d.click(d.app.appearance.mode.label())?;
            d.until("palette choices", |d| d.text(name).is_some())?;
        }
        d.click(name)?;
        d.click("Close")?;
        d.until("closed appearance dialog", |d| d.app.dialogs.open.is_none())
    };
    #[cfg(windows)]
    {
        choose_appearance(d, "Acrylic panels")?;
        assert!(!crate::appearance::Appearance::load()?.acrylic_panels);
        choose_appearance(d, "Acrylic panels")?;
        assert!(crate::appearance::Appearance::load()?.acrylic_panels);
    }
    choose_appearance(d, "Peak meter colors")?;
    assert!(!crate::appearance::Appearance::load()?.peak_meter_colors);
    choose_appearance(d, "Peak meter colors")?;
    assert!(crate::appearance::Appearance::load()?.peak_meter_colors);
    assert!(d.icon_center(crate::icons::Icon::Next)?.x < d.point("vol:")?.x);
    choose_appearance(d, "Flip transport controls")?;
    assert!(d.icon_center(crate::icons::Icon::Previous)?.x > d.point("vol:")?.x);
    assert!(crate::appearance::Appearance::load()?.flip_transport_controls);
    choose_appearance(d, "Gruvbox")?;
    let gruvbox_pill = crate::appearance::palette(&d.ctx).accent.gamma_multiply(0.3);
    assert_eq!(fill_at(d, nested, gruvbox_pill), Some(rect));
    let saved = crate::appearance::Appearance::load()?;
    assert!(saved.mode == crate::appearance::ThemeMode::Gruvbox && saved.flip_transport_controls);
    choose_appearance(d, "Flip transport controls")?;
    assert!(!crate::appearance::Appearance::load()?.flip_transport_controls);
    assert!(d.icon_center(crate::icons::Icon::Next)?.x < d.point("vol:")?.x);
    choose_appearance(d, "System")?;
    let bottom = copies(d, "Renamed mix")[1] + egui::vec2(10., 5.);
    d.click_at(bottom, PointerButton::Primary);
    assert!(!d.app.library.browse.nested_playlist);
    d.app.library.refresh_lists()?;
    d.until("restore bottom copy", |d| d.app.library.requests_idle())?;
    assert!(!d.app.library.browse.nested_playlist);
    d.click("All tracks")?;
    for name in ["Renamed mix", "mix 2", "Other branch"] {
        let id =
            d.app.library.browse.playlists.iter().find(|p| p.name == name).unwrap().id.as_raw();
        d.app.library.delete(id)?;
        d.until("delete both copies", |d| d.app.library.requests_idle() && d.text(name).is_none())?;
    }
    assert!(d.ctx.read_response(first.with("toggle")).is_none());
    println!(
        "ok: source actions, independent branches, animated clipping, preserved filters and duplicate playlist selection"
    );
    Ok(())
}

fn playlist_drop_checks(d: &mut Driver) -> Result<()> {
    let other = d
        .app
        .library
        .browse
        .sources
        .iter()
        .find(|s| s.id.as_raw() != 0)
        .ok_or("Drop checks need a second library source")?
        .id
        .clone();
    let files =
        d.app.library.browse.sources.iter().find(|s| s.id.as_raw() == 0).unwrap().id.clone();
    for (source, name) in [
        (Some(other), "Other source playlist"),
        (Some(files), "Music file playlist"),
        (None, "Global drop playlist"),
    ] {
        d.app.library.create_playlist(source, name, &[], "")?;
        d.until("create drop target", |d| {
            !d.app.library.writing()
                && d.app.library.browse.playlists.iter().any(|p| p.name == name)
        })?;
    }
    d.until("drag track metadata", |d| {
        !d.app.library.browse.searching
            && d.app.library.count() == 72
            && d.app.library.row(0).is_some()
    })?;
    let title = d.app.library.row(0).unwrap().title.clone();
    let from = d.point(&title)?;
    let to = d.point("Other source playlist")?;
    d.begin_drag(from, to);
    assert_eq!(
        d.output.platform_output.cursor_icon,
        egui::CursorIcon::NotAllowed,
        "a foreign source must reject the drag before release"
    );
    d.release_drag(to);
    d.click("Other source playlist")?;
    d.until("rejected drop leaves playlist empty", |d| !d.app.library.browse.searching)?;
    assert_eq!(d.app.library.count(), 0);
    for name in ["Music file playlist", "Global drop playlist"] {
        d.app.library.navigate(Page::Library)?;
        d.until("restore drag rows", |d| {
            !d.app.library.browse.searching
                && d.app.library.count() == 72
                && d.app.library.row(0).is_some()
        })?;
        let from = d.point(&title)?;
        let to = d.point(name)?;
        d.drag(from, to);
        d.click(name)?;
        d.until("accepted drop adds track", |d| {
            !d.app.library.writing()
                && !d.app.library.browse.searching
                && d.app.library.count() == 1
        })?;
    }
    for name in ["Other source playlist", "Music file playlist", "Global drop playlist"] {
        let id =
            d.app.library.browse.playlists.iter().find(|p| p.name == name).unwrap().id.as_raw();
        d.app.library.delete(id)?;
        d.until("remove drop fixture", |d| {
            !d.app.library.writing()
                && !d.app.library.browse.playlists.iter().any(|p| p.name == name)
        })?;
    }
    d.app.library.navigate(Page::Library)?;
    d.until("restore library after drops", |d| {
        !d.app.library.browse.searching
            && d.app.library.count() == 72
            && d.app.library.row(0).is_some()
    })?;
    println!(
        "ok: incompatible source drops are rejected during hover; matching and global drops succeed"
    );
    Ok(())
}

/* a minimized viewport runs App::logic without App::ui. a real SDK completion
must be able to deliver an owner-thread playback command in that path. */
fn hidden_playback_checks(d: &mut Driver) -> Result<()> {
    let expected = d.app.library.ids()[0];
    d.app
        .playback
        .borrow_mut()
        .control(::musikcore::PlaybackCommand::SeekTo(Duration::ZERO))
        .map_err(|e| e.to_string())?;
    let library = d.app.library.core().library().map_err(|e| e.to_string())?;
    let mut playback = d.app.library.core().playback().map_err(|e| e.to_string())?;
    let completed = std::rc::Rc::new(std::cell::RefCell::new(None));
    let reply = completed.clone();
    let request = library
        .sources(d.app.library.core(), move |result| {
            *reply.borrow_mut() =
                Some(result.and_then(|_| playback.control(::musikcore::PlaybackCommand::Previous)));
        })
        .map_err(|e| e.to_string())?;
    let mut input = egui::RawInput {
        focused: false,
        ..Default::default()
    };
    let root = input.viewports.get_mut(&egui::ViewportId::ROOT).unwrap();
    root.minimized = Some(true);
    root.occluded = Some(true);
    let passes = d.ctx.cumulative_pass_nr();
    eprintln!("waiting for minimized playback command");
    let mut frame = eframe::Frame::_new_kittest();
    loop {
        let _ = d.ctx.run_logic(&input, |ctx| eframe::App::logic(&mut d.app, ctx, &mut frame));
        if request.is_finished() && d.app.library.playing.id == expected {
            break;
        }
        d.wait_for_repaint(Duration::MAX);
    }
    completed
        .borrow_mut()
        .take()
        .ok_or("Hidden callback was not delivered")?
        .map_err(|e| e.to_string())?;
    assert_eq!(d.ctx.cumulative_pass_nr(), passes, "hidden playback must not draw a frame");
    d.frame(vec![]);
    println!(
        "ok: minimized application logic dispatches SDK callbacks and previous-track control without drawing"
    );
    Ok(())
}

// The last row is still selected after Stop. The transport should start at the top.
fn stopped_transport_checks(d: &mut Driver) -> Result<()> {
    use crate::icons::Icon;
    use ::musikcore::PlaybackTransportState::{Playing, Stopped};
    let first = d.app.library.ids()[0];
    assert!(d.app.selected.focus.is_some_and(|row| row > 0));
    let colors = crate::appearance::palette(&d.ctx);
    d.frame(vec![Event::PointerGone]);
    /* the hover animation can outlast the playback state change. */
    d.until("idle Play button after Stop", |d| {
        d.icon_center(Icon::Play).is_ok_and(|point| fill_at(d, point, colors.tile).is_some())
    })?;
    d.click_icon(Icon::Play)?;
    d.until("Play after Stop starts the first displayed track", |d| {
        d.app.library.playback_state.transport_state == Playing && d.app.library.playing.id == first
    })?;
    d.click_icon(Icon::Stop)?;
    d.until("stop first track", |d| d.app.library.playback_state.transport_state == Stopped)
}

fn library_action_checks(d: &mut Driver) -> Result<()> {
    let command = Modifiers {
        command: true,
        mac_cmd: cfg!(target_os = "macos"),
        ctrl: !cfg!(target_os = "macos"),
        ..Modifiers::NONE
    };
    let first = d.app.library.row(0).unwrap().title.clone();
    let third = d.app.library.row(2).unwrap().title.clone();
    let fifth = d.app.library.row(4).unwrap().title.clone();
    d.click(&first)?;
    d.modified_click(&third, command)?;
    assert_eq!(d.app.selected.rows.iter().copied().collect::<Vec<_>>(), vec![0, 2]);
    d.modified_click(
        &fifth,
        Modifiers {
            shift: true,
            ..Modifiers::NONE
        },
    )?;
    assert_eq!(d.app.selected.rows.iter().copied().collect::<Vec<_>>(), vec![2, 3, 4]);
    d.command(egui::Key::A);
    assert_eq!(d.app.selected.rows.len(), 72);
    d.choose_playlist_type("Regular playlist")?;
    for label in ["Playlist name", "Inline actions"] {
        if label == "Inline actions" {
            d.frame(vec![Event::Text(label.into())]);
        }
        d.frame(vec![]);
        let field = d.ctx.read_response(egui::Id::unique("inline-playlist")).unwrap().rect;
        let center = d.point(label)?;
        assert!(
            (center.y - field.center().y).abs() <= 1.0,
            "{label}: painted center {}, field center {}",
            center.y,
            field.center().y
        );
    }
    d.key(egui::Key::Enter);
    d.until("inline playlist creation", |d| {
        d.app.library.browse.playlists.iter().any(|p| p.name == "Inline actions")
    })?;
    assert!(d.app.dialogs.open.is_none() && d.app.playlist_draft.is_none());
    let playlist = d
        .app
        .library
        .browse
        .playlists
        .iter()
        .find(|p| p.name == "Inline actions")
        .unwrap()
        .id
        .as_raw();
    d.click(&first)?;
    d.modified_click(&third, command)?;
    let expected = vec![d.app.library.ids()[0], d.app.library.ids()[2]];
    d.drag(d.point(&first)?, d.point("Inline actions")?);
    d.click("Inline actions")?;
    d.until("batch playlist drop", |d| {
        !d.app.library.writing()
            && !d.app.library.browse.searching
            && d.app.library.ids() == expected
    })?;
    d.until("batch playlist rows", |d| d.app.library.row(1).is_some())?;
    let before = d.app.library.queue()?.len();
    let target = d.point("Now Playing")?;
    d.begin_drag(d.point("Inline actions")?, target);
    d.frame(vec![Event::PointerMoved(target)]);
    assert_eq!(d.output.platform_output.cursor_icon, egui::CursorIcon::Copy);
    d.release_drag(target);
    d.until("whole playlist drop", |d| {
        d.app
            .library
            .queue()
            .is_ok_and(|queue| queue.len() == before + 2 && queue.ids().ends_with(&expected))
    })?;
    d.click_at(d.point("Inline actions")?, PointerButton::Secondary);
    d.frame(vec![]);
    d.click("Add to queue")?;
    d.until("queue playlist from menu", |d| {
        d.app.library.queue().is_ok_and(|queue| queue.len() == before + 4)
    })?;
    d.click_at(target, PointerButton::Secondary);
    d.frame(vec![]);
    d.click("Clear play queue")?;
    d.until("clear queue from playlist", |d| {
        d.app.library.queue().is_ok_and(|queue| queue.is_empty())
    })?;
    assert_eq!(d.app.library.browse.page, Page::Playlist(playlist));
    println!("ok: drag and menu append whole playlists and clear without leaving the playlist");
    d.click(&first)?;
    d.modified_click(&third, command)?;
    d.key(egui::Key::Delete);
    d.until("batch removal", |d| {
        !d.app.library.writing() && !d.app.library.browse.searching && d.app.library.count() == 0
    })?;
    d.click_at(d.point("Inline actions")?, PointerButton::Secondary);
    d.frame(vec![]);
    d.click("Rename playlist")?;
    d.frame(vec![]);
    assert!(d.app.playlist_draft.is_some());
    d.command(egui::Key::A);
    d.frame(vec![Event::Text("Renamed inline".into())]);
    assert_eq!(
        d.app.playlist_draft.as_ref().map(|draft| draft.name.as_str()),
        Some("Renamed inline")
    );
    d.key(egui::Key::Enter);
    d.until("inline rename", |d| d.app.library.playlist_name(playlist) == "Renamed inline")?;
    d.choose_playlist_type("Regular playlist")?;
    d.frame(vec![Event::Text("Cancelled draft".into())]);
    d.key(egui::Key::Escape);
    assert!(d.app.playlist_draft.is_none());
    assert!(!d.app.library.browse.playlists.iter().any(|p| p.name == "Cancelled draft"));
    d.click("All tracks")?;
    /* artist names also appear in the track list. wait for the category above it. */
    let artist_visible = |d: &Driver, name: &str| {
        let points = (d.point(name), d.point("Title"));
        matches!(points, (Ok(artist), Ok(header)) if artist.y < header.y)
    };
    d.until("category action library", |d| {
        !d.app.library.browse.searching
            && !d.app.library.categories_loading()
            && d.app.library.count() == 72
            && artist_visible(d, "Artist 001")
    })?;
    d.click("Artist 001")?;
    d.until("first artist selection", |d| {
        !d.app.library.browse.searching
            && !d.app.library.categories_loading()
            && artist_visible(d, "Artist 002")
    })?;
    d.modified_click("Artist 002", command)?;
    d.until("artist union", |d| {
        !d.app.library.browse.searching
            && !d.app.library.categories_loading()
            && d.app.library.count() == 48
    })?;
    assert_eq!(d.app.library.browse.categories[1].selected.len(), 2);
    for letter in "003".chars() {
        d.frame(vec![Event::Text(letter.to_string())]);
    }
    d.until("typed artist narrows other panes", |d| {
        !d.app.library.browse.searching
            && !d.app.library.categories_loading()
            && d.app.library.count() == 24
            && d.app.library.browse.categories[1].choices.len() == 1
    })?;
    assert_eq!(d.app.library.browse.categories[0].choices[&0].name, "Jazz");
    d.key(egui::Key::Backspace);
    d.until("backspace broadens category", |d| {
        !d.app.library.browse.searching && d.app.library.count() == 72
    })?;
    d.key(egui::Key::Escape);
    d.until("escape clears category typing", |d| {
        !d.app.library.browse.searching
            && !d.app.library.categories_loading()
            && artist_visible(d, "Artist 002")
    })?;
    let artist = d.point("Artist 002")?;
    d.click_at(artist, PointerButton::Primary);
    d.click_at(artist, PointerButton::Primary);
    d.until("category double-click playback", |d| {
        d.app.library.playing.artist == "Artist 002"
            && d.app.library.playback_state.transport_state
                == ::musikcore::PlaybackTransportState::Playing
    })?;
    d.click_icon(crate::icons::Icon::Pause)?;
    d.until("pause before revealing the current track", |d| {
        d.app.library.playback_state.transport_state == ::musikcore::PlaybackTransportState::Paused
    })?;
    let playing = d.app.library.playing.id;
    d.command(egui::Key::K);
    d.until("show the paused track in the unfiltered library", |d| {
        let library = &d.app.library;
        !library.browse.searching
            && library.count() == 72
            && d.app.selected.focus.and_then(|row| library.ids().get(row)) == Some(&playing)
            && library.browse.categories.iter().all(|category| !category.active())
    })?;
    d.click_icon(crate::icons::Icon::Play)?;
    d.until("resume the same track from the transport", |d| {
        d.app.library.playing.id == playing
            && d.app.library.playback_state.transport_state
                == ::musikcore::PlaybackTransportState::Playing
    })?;
    let last = d.app.library.count() - 1;
    let playing = d.app.library.ids()[last];
    d.app.library.play(last, playing)?;
    d.until("play the last track", |d| {
        d.app.library.playing.id == playing
            && d.app.library.playback_state.transport_state
                == ::musikcore::PlaybackTransportState::Playing
    })?;
    d.app.scroll_to = Some(0);
    d.frame(vec![]);
    assert!(!d.app.viewport.contains(&last));
    let modifiers = Modifiers {
        ctrl: true,
        command: true,
        ..Modifiers::NONE
    };
    d.frame(vec![Event::Key {
        key: egui::Key::K,
        physical_key: None,
        pressed: true,
        repeat: false,
        modifiers,
    }]);
    let source = d.app.library.source_revision();
    let row = egui::Id::unique(("track-row", source, Page::Library, last));
    let table = egui::Id::unique(("track-list", source, Page::Library));
    for frame in 0..4 {
        let bounds = d.ctx.read_response(table).ok_or("Missing track list")?.rect;
        let rect = d.ctx.read_response(row).ok_or_else(|| format!(
            "Ctrl+K did not render row {last}; viewport {:?}, selection {:?}, searching {}, playing {}",
            d.app.viewport, d.app.selected.focus, d.app.library.browse.searching, d.app.library.playing.id
        ))?.rect;
        assert!(
            bounds.contains(rect.center()),
            "Ctrl+K frame {frame}: playing row {rect:?} outside list {bounds:?}; viewport {:?}",
            d.app.viewport
        );
        assert_eq!(d.app.selected.focus, Some(last));
        d.frame(vec![]);
    }
    println!("ok: Ctrl+K jumps to the last playing row in the first frame and stays there");
    d.app
        .playback
        .borrow_mut()
        .control(::musikcore::PlaybackCommand::Stop)
        .map_err(|e| e.to_string())?;
    d.until("stop category playback", |d| {
        d.app.library.playback_state.transport_state == ::musikcore::PlaybackTransportState::Stopped
    })?;
    stopped_transport_checks(d)?;
    d.click("All artists")?;
    d.until("restore category drag", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    d.drag(d.point("Artist 003")?, d.point("Renamed inline")?);
    d.click("Renamed inline")?;
    d.until("whole artist playlist drop", |d| {
        !d.app.library.writing() && !d.app.library.browse.searching && d.app.library.count() == 24
    })?;
    d.app.library.delete(playlist)?;
    d.until("cleanup action playlist", |d| {
        !d.app.library.writing()
            && !d.app.library.browse.playlists.iter().any(|p| p.id.as_raw() == playlist)
    })?;
    d.click("All tracks")?;
    d.until("clear category action filters", |d| {
        !d.app.library.browse.searching && !d.app.library.categories_loading()
    })?;
    d.click("All artists")?;
    d.until("restore action library", |d| {
        !d.app.library.browse.searching
            && !d.app.library.categories_loading()
            && d.app.library.count() == 72
            && d.app.library.row(4).is_some()
    })?;
    println!(
        "ok: multi-selection, batch drops/removal, inline creation/rename/cancel, category typing/playback/drag"
    );
    Ok(())
}

fn smart_playlist_checks(d: &mut Driver) -> Result<()> {
    d.choose_playlist_type("Smart playlist")?;
    d.until("smart editor", |d| d.text("Match all rules").is_some())?;
    d.frame(vec![]);
    d.frame(vec![Event::Text("Smart actions".into())]);
    d.frame(vec![]);

    // Edit the value beside the default Title / contains comparison, then
    // invert the root group and ensure a schema refresh keeps the draft.
    let title = d.app.library.row(0).unwrap().title.clone();
    let comparison = d.point("contains")?;
    d.click_at(comparison + egui::vec2(180.0, 0.0), PointerButton::Primary);
    d.frame(vec![Event::Text(title)]);
    d.until("title condition", |d| d.text("1 track matches").is_some())?;
    d.click("Not")?;
    d.until("negated title", |d| d.text("71 tracks match").is_some())?;
    d.click("Refresh")?;
    d.until("preserve draft", |d| d.text("71 tracks match").is_some())?;
    d.frame(vec![]);
    d.click("+ Group")?;
    d.until("nested rules", |d| d.text("Match all rules").is_some() && d.text("Remove").is_some())?;
    // Remove all three rows. Removing the last top-level rule clears the filter.
    for _ in 0..2 {
        // Let the modal settle at its new height before targeting the next row.
        for _ in 0..4 {
            d.frame(vec![]);
        }
        d.click("Remove")?;
    }
    d.until("unrestricted query", |d| d.text("72 tracks match").is_some())?;
    d.click("Save")?;
    d.until("smart playlist selection", |d| {
        d.app.dialogs.smart.is_none()
            && d.app.library.browse.playlists.iter().any(|p| p.name == "Smart actions")
            && !d.app.library.browse.searching
    })?;
    assert!(!d.app.library.mutable_rows());
    assert_eq!(d.app.library.count(), 72);
    d.click_at(d.point("Smart actions")?, PointerButton::Secondary);
    d.until("edit smart menu", |d| d.text("Edit rules…").is_some())?;
    d.click("Edit rules…")?;
    d.until("read smart playlist", |d| d.text("72 tracks match").is_some())?;
    d.click("Limit to")?;
    d.until("limited query", |d| d.text("50 tracks match").is_some())?;
    d.click("Save")?;
    d.until("saved limited playlist", |d| {
        d.app.dialogs.smart.is_none()
            && d.app.library.count() == 50
            && !d.app.library.browse.searching
    })?;
    d.click_at(d.point("Smart actions")?, PointerButton::Secondary);
    d.until("fixed copy menu", |d| d.text("Save as regular playlist…").is_some())?;
    d.click("Save as regular playlist…")?;
    d.until("copy prompt", |d| d.text("Smart actions copy").is_some())?;
    d.click("Save")?;
    d.until("saved copy", |d| {
        d.app.dialogs.smart.is_none()
            && d.app.library.mutable_rows()
            && !d.app.library.browse.searching
            && d.app.library.count() == 50
    })?;
    d.click("All tracks")?;
    for name in ["Smart actions", "Smart actions copy"] {
        let id =
            d.app.library.browse.playlists.iter().find(|p| p.name == name).unwrap().id.as_raw();
        d.app.library.delete(id)?;
        d.until("remove test playlist", |d| {
            !d.app.library.writing()
                && !d.app.library.browse.playlists.iter().any(|p| p.id.as_raw() == id)
        })?;
    }
    d.until("return to full library", |d| {
        d.app.library.row(0).is_some() && d.app.library.count() == 72
    })?;
    println!("ok: smart playlist editing, match counts, membership protection and fixed copies");
    Ok(())
}

/* the launcher copies one fixture track into a second directory so stale
results or paths from the default library cannot satisfy these checks. */
fn check_local_tabs(d: &mut Driver) -> Result<()> {
    let path = Path::new(&std::env::var_os("XDG_CONFIG_HOME").unwrap()).join("subset");
    let path = path.to_str().ok_or("Invalid fixture path")?;
    let default_paths = d.app.library.local_paths(LOCAL)?;
    let original = d.app.library.settings().clone();

    let editor = |d: &Driver| d.centered_dialog("Local Libraries", "Apply");
    let edit = |d: &mut Driver| -> Result<()> {
        d.click_icon(crate::icons::Icon::Settings)?;
        d.until("local library settings", |d| d.text("Local Libraries…").is_some())?;
        d.click("Local Libraries…")?;
        d.until("local library editor", editor)
    };
    let add = d.ctx.read_response(egui::Id::unique("new-tab")).unwrap().rect.center();
    d.click_at(add, PointerButton::Primary);
    d.until("add library menu", |d| d.text("New local library…").is_some())?;
    d.click("New local library…")?;
    d.until("library name field", |d| editor(d) && d.text("Library name").is_some())?;
    let discarded = |d: &Driver| {
        editor(d) && d.text("New library").is_none() && d.text("Library name").is_none()
    };
    d.click("Default local library")?;
    d.until("discard untouched new library", discarded)?;
    d.click("New")?;
    d.until("new library name field", |d| d.text("Library name").is_some())?;
    d.frame(vec![Event::Text("   ".into())]);
    d.key(egui::Key::Tab);
    d.until("discard whitespace-only new library", discarded)?;
    d.click("New")?;
    d.until("another new library name field", |d| d.text("Library name").is_some())?;
    let panel = |label| -> Result<Rect> {
        let point = d.point(label)?;
        fill_at(d, point, crate::appearance::palette(&d.ctx).panel)
            .ok_or_else(|| format!("Missing panel around {label}"))
    };
    let libraries = panel("Default local library")?;
    let directories = panel("No music directories added.")?;
    assert!(libraries.top() < directories.top() && libraries.bottom() > directories.bottom());
    assert!(d.point("Library name")?.x > libraries.right());
    assert!(d.point("Scan on startup")?.x > libraries.right());
    assert!((directories.width() - 2. * libraries.width()).abs() < 3.);
    let name = d.ctx.memory(|m| m.focused()).expect("new library name has focus");
    d.key(egui::Key::Enter);
    assert!(d.ctx.memory(|m| m.has_focus(name)), "Enter left the empty name field");
    d.frame(vec![Event::Text("   ".into())]);
    d.key(egui::Key::Enter);
    assert!(d.ctx.memory(|m| m.has_focus(name)), "Enter accepted a whitespace-only name");
    d.command(egui::Key::A);
    d.frame(vec![Event::Text("B-Sides".into())]);
    d.key(egui::Key::Enter);
    assert!(!d.ctx.memory(|m| m.has_focus(name)), "Enter did not finish the valid name");
    d.until("named draft", |d| d.text("B-Sides").is_some())?;
    d.click_at(d.ctx.read_response(name).unwrap().rect.center(), PointerButton::Primary);
    d.command(egui::Key::A);
    d.key(egui::Key::Backspace);
    d.until("cleared name", |d| d.text("Library name").is_some())?;
    d.click("Default local library")?;
    d.until("restored previous name", |d| d.text("B-Sides").is_some())?;
    d.click("B-Sides")?;
    d.until("reselected draft", |d| d.text("No music directories added.").is_some())?;
    d.click("Scan on startup")?;
    assert!(d.text("Absolute directory path").is_none() && d.text("Browse…").is_none());
    // Exercise the real picker handoff without opening a system dialog in CI.
    let pick = |d: &mut Driver, button: &str, folder: Option<&str>| {
        let Some(crate::dialogs::Editor::LocalLibraries(manager)) = &mut d.app.dialogs.open else {
            return Err("Missing local library editor".into());
        };
        manager.next_folder = Some(folder.map(Into::into));
        d.click(button)?;
        assert!(
            matches!(&d.app.dialogs.open, Some(crate::dialogs::Editor::LocalLibraries(m)) if m.picking())
        );
        d.until("folder picker result", |d| {
            matches!(&d.app.dialogs.open, Some(crate::dialogs::Editor::LocalLibraries(m)) if !m.picking())
        })
    };
    pick(d, "Add…", None)?;
    assert!(d.text("No music directories added.").is_some());
    pick(d, "Open…", Some(path))?;
    assert!(d.text("Choose a directory containing musik.db.").is_some());
    pick(d, "Add…", Some(path))?;
    assert!(d.text(path).is_some());
    pick(d, "Add…", Some(path))?;
    d.click("Remove directory")?;
    d.until("removed directory", |d| d.text("No music directories added.").is_some())?;
    pick(d, "Add…", Some(path))?;
    d.click("Apply")?;
    d.until("named tab", |d| d.app.dialogs.open.is_none() && d.text("B-Sides").is_some())?;
    let (saved, _) = ::musikcore::LibrarySettings::load().map_err(|e| e.to_string())?;
    let entry = saved.locals.first().ok_or("Missing saved local library")?;
    assert_eq!(entry.name, "B-Sides");
    assert_eq!(d.app.library.settings().selected, entry.id);
    assert!(!entry.options.scan_on_startup && entry.options.remove_missing_files);
    assert_eq!(saved.default_local, original.default_local);
    let paths = d.app.library.local_paths(entry.id)?;
    assert_eq!(paths.len(), 1);
    assert_eq!(Path::new(&paths[0]), Path::new(path));
    assert_eq!(d.app.library.local_paths(LOCAL)?, default_paths);

    d.click("Local")?;
    d.until("default tab after adding a library", |d| {
        d.app.library.settings().selected == LOCAL && d.app.library.count() == 72
    })?;
    d.click("B-Sides")?;
    d.until("named library scan", |d| {
        d.app.library.settings().selected == entry.id && d.app.library.count() == 1
    })?;
    edit(d)?;
    d.click("Remove…")?;
    d.until("confirm local library removal", |d| d.centered_dialog("Local Libraries", "Remove"))?;
    d.click("Remove")?;
    d.until("default after removal", editor)?;
    d.click("Apply")?;
    d.until("return to default library", |d| {
        d.app.dialogs.open.is_none()
            && d.app.library.settings().locals.is_empty()
            && d.app.library.count() == 72
    })?;
    assert!(Path::new(&entry.directory).join("musik.db").is_file());

    edit(d)?;
    pick(d, "Open…", Some(&entry.directory))?;
    d.until("pending library", editor)?;
    d.command(egui::Key::A);
    d.frame(vec![Event::Text("Archive".into())]);
    d.until("renamed existing library", |d| d.text("Archive").is_some())?;
    d.click("Apply")?;
    d.until("database upgrade warning", |d| d.centered_dialog("Local Libraries", "Open in Place"))?;
    d.click("Cancel")?;
    d.until("preserved draft", |d| editor(d) && d.text("Archive").is_some())?;
    assert!(d.app.library.settings().locals.is_empty());
    d.click("Apply")?;
    d.until("confirm opening in place", |d| d.centered_dialog("Local Libraries", "Open in Place"))?;
    d.click("Open in Place")?;
    d.until("reopened library", |d| {
        d.app.dialogs.open.is_none() && d.text("Archive").is_some() && d.app.library.count() == 1
    })?;
    let reopened = d.app.library.settings().selected;
    assert_eq!(d.app.library.local_paths(reopened)?, paths);

    use crate::library::adapter_checks::index_event;
    use ::musikcore::IndexerEvent;
    d.until("reopened library totals", |d| d.app.library.totals().is_some())?;
    let summary = d.app.track_summary();
    let tab = d.ctx.read_response(egui::Id::unique(("tab", reopened))).unwrap().rect;
    let local_tab = d.ctx.read_response(egui::Id::unique(("tab", LOCAL))).unwrap().rect;
    let markers = |d: &Driver, tab: egui::Rect| {
        let accent = crate::appearance::palette(&d.ctx).accent;
        d.output
            .shapes
            .iter()
            .filter_map(|shape| match &shape.shape {
                Shape::Rect(r) if r.fill == accent && tab.contains_rect(r.rect) => Some(r.rect),
                _ => None,
            })
            .collect::<Vec<_>>()
    };
    let reduced = d.app.reduced_motion;
    d.app.reduced_motion = false;
    index_event(&mut d.app.library, reopened, IndexerEvent::Started(0));
    index_event(&mut d.app.library, LOCAL, IndexerEvent::Started(0));
    d.frame(vec![]);
    assert_eq!(d.app.track_summary(), summary);
    assert_eq!(d.app.library.scan_updates(reopened), Some(0));
    /* follow a full sweep, including the handoff at opposite ends of the rail. */
    let mut wrapped = false;
    let mut previous = None;
    for _ in 0..40 {
        let segments = markers(d, tab);
        let local = markers(d, local_tab);
        let distance = (segments[0].left() - tab.left()) - (local[0].left() - local_tab.left());
        assert!(distance.abs() > 0.3 * (tab.width() - 22.));
        match segments.as_slice() {
            [single] => {
                if let Some(left) = previous {
                    assert!(single.left() > left);
                }
                previous = Some(single.left());
            }
            [outgoing, incoming] => {
                assert!((outgoing.right() - (tab.right() - 11.)).abs() < 0.1);
                assert!((incoming.left() - (tab.left() + 11.)).abs() < 0.1);
                wrapped = true;
                previous = None;
            }
            _ => return Err("Expected a continuous scan underline".into()),
        }
        d.frame(vec![]);
    }
    assert!(wrapped);
    d.app.selected.select(0, false, false);
    index_event(&mut d.app.library, reopened, IndexerEvent::Progress(1));
    d.frame(vec![]);
    assert!(!d.app.library.browse.searching && d.app.selected.rows.contains(&0));
    assert_eq!(d.app.library.scan_updates(reopened), Some(1));
    d.app.selected.clear();

    index_event(&mut d.app.library, LOCAL, IndexerEvent::Cancelled(0));
    d.app.reduced_motion = true;
    d.frame(vec![]);
    let still = markers(d, tab);
    assert_eq!(still.len(), 1);
    assert!((still[0].center().x - tab.center().x).abs() < 0.1);
    d.frame(vec![]);
    assert_eq!(markers(d, tab), still);
    d.app.reduced_motion = reduced;
    d.click("Local")?;
    index_event(&mut d.app.library, reopened, IndexerEvent::Progress(17));
    let point = d.point("Archive")?;
    d.frame(vec![Event::PointerMoved(point)]);
    d.until("background scan tooltip", |d| {
        d.text("Indexing Archive\nTracks processed: 17").is_some()
    })?;
    assert_eq!(d.app.library.settings().selected, LOCAL);
    assert_eq!(d.app.library.scan_updates(LOCAL), None);
    index_event(&mut d.app.library, reopened, IndexerEvent::Cancelled(17));
    d.frame(vec![]);
    assert_eq!(d.app.library.scan_updates(reopened), None);
    assert!(markers(d, tab).is_empty());

    d.app.library.apply_settings(original, false)?;
    d.until("restore fixture library", |d| d.app.library.count() == 72)?;
    println!("ok: named local tabs keep separate paths, scan preferences and databases on reopen");
    Ok(())
}

/* exercise the painted strip with a closed loopback port. no public host or
saved credential is needed to hold multiple tabs in the offline state. */
fn check_tabs(d: &mut Driver) -> Result<()> {
    use crate::libraries::Server;
    use ::musikcore::LibrarySettings;
    let listener = std::net::TcpListener::bind(("127.0.0.1", 0)).unwrap();
    let port = listener.local_addr().unwrap().port();
    drop(listener);
    let settings = LibrarySettings {
        servers: (1..=7)
            .map(|id| Server {
                id,
                name: format!("Room {id}"),
                control_playback_on_server: id == 3,
                host: "127.0.0.1".into(),
                metadata_port: port,
                ..Default::default()
            })
            .collect(),
        tabs: (LOCAL..=7).collect(),
        ..Default::default()
    };
    d.app.library.apply_settings(settings, true)?;
    d.until("offline tabs", |d| (1..=7).all(|id| d.app.library.offline_reason(id).is_some()))?;
    d.frame(vec![]);
    assert!(d.text("Room 3").is_some() && d.text("Room 4").is_none());
    let control = |d: &Driver, id: egui::Id| d.ctx.read_response(id).unwrap().rect.center();
    let x = d.point("Room 2")?.x;
    let step = d.point("Room 3")?.x - x;
    assert!(step > 130.);
    d.click_at(control(d, egui::Id::unique("Scroll tabs right")), PointerButton::Primary);
    d.frame(vec![]);
    let midway = d.point("Room 2")?.x;
    d.until("finished paging", |d| d.text("Local").is_none())?;
    let end = d.point("Room 2")?.x;
    assert!((x - end - step).abs() < 1.);
    if !d.app.reduced_motion {
        assert!(end < midway && midway < x);
    }
    assert_eq!(d.app.library.settings().selected, LOCAL);
    d.drag(d.point("Room 1")?, d.point("Room 3")?);
    d.frame(vec![]);
    assert_eq!(d.app.library.settings().tabs, [LOCAL, 2, 3, 1, 4, 5, 6, 7]);
    d.click_at(d.point("Room 2")?, PointerButton::Secondary);
    d.until("offline tab menu", |d| d.text("Reconnect").is_some())?;
    d.click("Control playback on the server")?;
    d.until("change background playback mode", |d| d.app.library.controls_server(2))?;
    assert_eq!(d.app.library.settings().selected, LOCAL);
    assert!(d.app.library.offline_reason(2).is_some());
    d.click_at(d.point("Room 2")?, PointerButton::Secondary);
    d.until("offer streaming", |d| d.text("Stream to this computer").is_some())?;
    d.click("Stream to this computer")?;
    d.until("restore streaming", |d| !d.app.library.controls_server(2))?;
    d.click_at(d.point("Room 2")?, PointerButton::Secondary);
    d.until("reopen tab menu", |d| d.text("Edit Connection…").is_some())?;
    let wait_for_editor = |d: &mut Driver| -> Result<()> {
        d.until("centered connection form", |d| d.centered_dialog("Remote Libraries", "Apply"))
    };
    assert!(d.point("Edit Connection…")?.y > d.point("Reconnect")?.y);
    d.click("Edit Connection…")?;
    wait_for_editor(d)?;
    d.click("Remove…")?;
    d.until("editor targets the clicked tab", |d| d.text("Remove “Room 2”?").is_some())?;
    d.key(egui::Key::Escape);
    d.until("back to connection editor", |d| d.text("Remove").is_none())?;
    d.click("Apply")?;
    d.until("background tab offline after Apply", |d| {
        d.text("Remote Libraries").is_none()
            && d.text("Room 2").is_some()
            && d.app.library.offline_reason(2).is_some()
    })?;
    assert_eq!(d.app.library.settings().selected, LOCAL);
    d.click_at(d.point("Room 2")?, PointerButton::Secondary);
    d.until("reopen offline tab menu", |d| d.text("Reconnect").is_some())?;
    d.click("Reconnect")?;
    d.until("background retry", |d| d.app.library.offline_reason(2).is_some())?;
    assert_eq!(d.app.library.settings().selected, LOCAL);
    d.app.begin_playlist_edit(None, "Must not cross sources".into(), None);
    d.frame(vec![]);
    assert!(d.app.playlist_draft.is_some());
    d.click("Room 3")?;
    d.until("selected offline tab", |d| d.text("Room 3 is disconnected").is_some())?;
    assert_eq!(d.app.library.settings().selected, 3);
    assert!(d.app.playlist_draft.is_none());
    assert!(d.text("Playback unavailable").is_some());
    assert!(
        d.text("Browse by source").is_none()
            && d.text("Genres").is_none()
            && d.text("Reconnect").is_some()
    );
    d.click("Reconnect")?;
    d.until("retry reports offline", |d| d.text("Room 3 is disconnected").is_some())?;
    let reconnect = d.text("Reconnect").unwrap().0;
    let edit = d.text("Edit Connection…").unwrap().0;
    assert!(reconnect.right() < edit.left() && reconnect.y_range().contains(edit.center().y));
    let close = egui::Id::unique(("tab", 2_u64)).with("close");
    d.click_at(control(d, close), PointerButton::Primary);
    d.frame(vec![]);
    assert!(d.text("Close tab?").is_some());
    d.click("Cancel")?;
    d.frame(vec![]);
    assert!(d.app.library.settings().tabs.contains(&2));
    d.click_at(d.point("Room 2")?, PointerButton::Middle);
    d.frame(vec![]);
    assert!(d.text("Close tab?").is_some());
    d.click("Close tab")?;
    d.frame(vec![]);
    assert!(!d.app.library.settings().tabs.contains(&2));
    assert!(d.app.library.settings().remote(2).is_some());
    assert_eq!(d.app.library.settings().selected, 3);
    assert!(
        d.app.library.offline_reason(3).is_some(),
        "closing another tab retried the selected offline server"
    );
    d.click_at(control(d, egui::Id::unique("new-tab")), PointerButton::Primary);
    d.until("add library menu", |d| d.text("New remote library…").is_some())?;
    d.click("New remote library…")?;
    wait_for_editor(d)?;
    d.frame(vec![Event::Text("New room".into())]);
    d.until("new remote draft", |d| d.text("New room").is_some())?;
    d.click("Cancel")?;
    d.until("discarded new remote", |d| d.app.dialogs.open.is_none())?;
    assert_eq!(d.app.library.settings().servers.len(), 7);
    assert_eq!(d.app.library.settings().title(3), "Room 3");
    let open_manager = |d: &mut Driver| -> Result<()> {
        d.click_icon(crate::icons::Icon::Settings)?;
        d.until("remote library settings", |d| d.text("Remote Libraries…").is_some())?;
        d.click("Remote Libraries…")?;
        wait_for_editor(d)
    };
    let remove = |d: &mut Driver| -> Result<()> {
        d.click("Remove…")?;
        d.frame(vec![]);
        assert!(d.text("Remove “Room 3”?").is_some(), "Missing removal confirmation");
        assert!(d.text("WebSocket").is_some(), "Removal replaced the connection form");
        Ok(())
    };
    d.click("Edit Connection…")?;
    wait_for_editor(d)?;
    remove(d)?;
    d.key(egui::Key::Enter);
    assert!(d.text("Remove “Room 3”?").is_some(), "Enter bypassed confirmation");
    d.key(egui::Key::Escape);
    d.until("back to the draft", |d| d.text("Remove").is_none() && d.text("WebSocket").is_some())?;
    for finish in ["Cancel", "Apply"] {
        remove(d)?;
        d.click("Remove")?;
        d.until("confirmation dismissed", |d| {
            d.text("Remove").is_none() && d.text("Apply").is_some()
        })?;
        assert!(d.app.library.settings().tabs.contains(&3));
        d.click(finish)?;
        d.until("connections closed", |d| d.text("Remote Libraries").is_none())?;
        if finish == "Cancel" {
            assert!(d.app.library.settings().remote(3).is_some());
            assert_eq!(d.app.library.settings().selected, 3);
            open_manager(d)?;
        }
    }
    assert!(d.app.library.settings().remote(3).is_none());
    assert!(!d.app.library.settings().tabs.contains(&3));
    assert_eq!(d.app.library.settings().selected, LOCAL);
    println!(
        "ok: removal keeps the form visible, Escape preserves the draft and only Apply removes the remote library"
    );
    d.app.library.apply_settings(LibrarySettings::default(), false)?;
    d.frame(vec![]);
    assert!(d.text("Local").is_some() && d.text("Browse by source").is_some());
    println!(
        "ok: animated paging, drag reorder, offline selection, retry, scoped editor dismissal and confirmed close"
    );
    Ok(())
}
