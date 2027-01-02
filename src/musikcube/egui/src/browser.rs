mod categories;
mod sidebar;
mod tabs;
mod toolbar;
mod tracks;
mod transport;

/* the desktop shell follows the WinUI reference. presentation state lives here;
Library owns SDK handles and Dialogs owns modal drafts and platform operations. */
use crate::{
    dialogs::{Dialogs, Editor},
    library::{CategoryAction, CategoryQuery, Library},
    model::{self, Choice, Column, Page, ROW_HEIGHT, SEARCH_DELAY, SPECTRUM_INTERVAL, Spectrum},
    musikcore::Result,
    widgets::{self, *},
};
use eframe::egui::{
    self, Align, Color32, FontId, Frame, Id, Layout, Rect, RichText, Sense, Stroke, Ui, UiBuilder,
    pos2, vec2,
};
use std::{
    borrow::Cow,
    cell::RefCell,
    path::Path,
    rc::Rc,
    time::{Duration, Instant},
};

const HEADER_HORIZONTAL_PADDING: f32 = 4.0;
const MENU_HORIZONTAL_PADDING: f32 = 12.0;

fn row_font(emphasized: bool) -> FontId {
    if emphasized {
        widgets::bold(13.0)
    } else {
        FontId::proportional(13.0)
    }
}

#[derive(Clone, Copy, PartialEq)]
pub enum Screen {
    Library,
    Indexer,
}
#[derive(Clone)]
struct DraggedTrack {
    source: u64,
    source_id: Option<i32>,
    playlist_compatible: bool,
    revision: u64,
    page: Page,
    row: usize,
    rows: Vec<usize>,
    category: Option<CategoryQuery>,
    title: String,
}
struct DraggedPlaylist {
    source: u64,
    id: i64,
}
#[derive(Clone)]
struct DraggedColumn(Column);

struct PlaylistDraft {
    target: Option<i64>,
    name: String,
    revision: u64,
    source: Option<::musikcore::SourceId>,
    first_frame: bool,
}

pub struct Browser {
    appearance: crate::appearance::Appearance,
    blurred: bool,
    #[cfg(target_os = "linux")]
    pub(crate) backdrop: Option<crate::backdrop::Backdrop>,
    queue_menu: Option<::musikcore::PlayQueue>,
    pub(crate) playback: Rc<RefCell<::musikcore::Playback>>,
    pub(crate) library: Library,
    dialogs: Dialogs,
    search_at: Option<Instant>,
    selected: model::RowSelection,
    selection_revision: u64,
    category_focus: Option<usize>,
    playlist_draft: Option<PlaylistDraft>,
    columns: Vec<Column>,
    column_shares: Option<[f32; 5]>,
    category_height: f32,
    sidebar_width: f32,
    viewport: std::ops::Range<usize>,
    scroll_to: Option<usize>,
    reveal_startup_track: bool,
    reveal_track: Option<i64>,
    reveal_queue_row: bool,
    focus_revealed_track: bool,
    jump_revealed_track: bool,
    revealed_track_row: Option<usize>,
    spectrum: Spectrum,
    spectrum_at: Instant,
    player_at: Instant,
    visualizer_active: bool,
    visualizer_at: Instant,
    reduced_motion: bool,
    tabs: tabs::TabStrip,
    source_revision: u64,
    sidebar_chosen: bool,
    artwork_texture: Option<egui::TextureId>,
    artwork_appeared: Instant,
    restore_categories: bool,
    #[cfg(feature = "ui-tests")]
    capture: crate::capture::Capture,
}
fn source_name(label: &str) -> &str {
    label.strip_suffix(')').and_then(|name| name.rsplit_once(" (")).map_or(label, |(name, _)| name)
}

impl Browser {
    pub fn new(
        ctx: &egui::Context,
        plugins: &Path,
        screen: Screen,
        remote: Option<&str>,
        search: Option<&str>,
        blurred: bool,
    ) -> Result<Self> {
        widgets::theme(ctx);
        let reduced_motion = reduce_motion();
        if reduced_motion {
            ctx.all_styles_mut(|style| style.animation_time = 0.0);
        }
        let runtime = crate::musikcore::Runtime::library(plugins, crate::ui_wake(ctx))?;
        let playback = Rc::new(RefCell::new(runtime.core().playback().map_err(|e| e.to_string())?));
        let mut library = Library::new(runtime, &playback)?;
        let appearance = crate::appearance::Appearance::load().unwrap_or_else(|error| {
            library.report(format!("Could not load appearance. {error}"), true, false);
            Default::default()
        });
        appearance.apply(ctx);
        #[cfg(feature = "ui-tests")]
        crate::capture::prepare(&mut library, ctx)?;
        let mut settings = library.settings().clone();
        let mut dialogs = Dialogs::new();
        if let Some(host) = remote {
            let id = settings.servers.iter().find(|s| s.host == host).map(|s| s.id).unwrap_or_else(
                || {
                    let id = crate::libraries::next_id(&settings);
                    settings.servers.push(crate::libraries::Server {
                        id,
                        host: host.into(),
                        ..Default::default()
                    });
                    id
                },
            );
            settings.set_open(id, true);
            settings.selected = id;
        }
        library.apply_settings(settings, true)?;
        if let Some(search) = search {
            library.browse.filter = search.into();
            library.refresh()?;
        }
        let selected = library.settings().selected;
        if screen == Screen::Indexer
            || (library.settings().locals.is_empty()
                && library.settings().servers.is_empty()
                && library.local_state(selected).is_some()
                && library.local_paths(selected)?.is_empty())
        {
            dialogs.local_libraries(&mut library, selected);
        }
        let app = Self {
            appearance,
            blurred,
            #[cfg(target_os = "linux")]
            backdrop: None,
            queue_menu: None,
            playback,
            library,
            dialogs,
            search_at: None,
            selected: Default::default(),
            selection_revision: 0,
            category_focus: None,
            playlist_draft: None,
            columns: vec![
                Column::Number,
                Column::Title,
                Column::Artist,
                Column::Album,
                Column::Time,
            ],
            column_shares: None,
            category_height: 156.0,
            sidebar_width: 214.0,
            viewport: 0..0,
            scroll_to: None,
            reveal_startup_track: search.is_none(),
            reveal_track: None,
            reveal_queue_row: false,
            focus_revealed_track: false,
            jump_revealed_track: false,
            revealed_track_row: None,
            spectrum: Spectrum::default(),
            spectrum_at: Instant::now(),
            player_at: Instant::now(),
            visualizer_active: false,
            visualizer_at: Instant::now(),
            reduced_motion,
            tabs: Default::default(),
            source_revision: 0,
            sidebar_chosen: false,
            artwork_texture: None,
            artwork_appeared: Instant::now(),
            restore_categories: false,
            #[cfg(feature = "ui-tests")]
            capture: crate::capture::Capture::new(),
        };
        #[cfg(feature = "ui-tests")]
        {
            let mut app = app;
            app.prepare_capture(ctx)?;
            Ok(app)
        }
        #[cfg(not(feature = "ui-tests"))]
        {
            Ok(app)
        }
    }
    fn navigate(&mut self, page: Page) {
        self.reveal_startup_track = false;
        self.reveal_track = None;
        self.reveal_queue_row = page == Page::Queue;
        self.selected.clear();
        self.scroll_to = Some(0);
        let result = self.library.navigate(page);
        self.library.action(result);
    }
    fn reveal_playback(&mut self, ui: &mut Ui) {
        let shortcut = ui.input_mut(|i| {
            i.consume_key(egui::Modifiers::CTRL, egui::Key::K)
                || i.consume_key(egui::Modifiers::COMMAND, egui::Key::K)
        });
        if shortcut
            || ui.input(|i| {
                i.events.iter().any(|event| {
                    matches!(
                        event,
                        egui::Event::Key {
                            pressed: true,
                            ..
                        } | egui::Event::PointerButton {
                            pressed: true,
                            ..
                        } | egui::Event::MouseWheel { .. }
                    )
                })
            })
        {
            self.reveal_startup_track = false;
            self.reveal_track = None;
            self.revealed_track_row = None;
        }
        if shortcut {
            let reuse_results =
                self.search_at.take().is_none() && self.library.unfiltered_library_ready();
            self.category_focus = None;
            self.restore_categories = false;
            self.reveal_queue_row = false;
            self.selected.clear();
            self.reveal_track = self.library.has_active_track().then_some(self.library.playing.id);
            let result = if reuse_results {
                Ok(())
            } else {
                self.library.open_unfiltered_library()
            };
            if result.is_err() {
                self.reveal_track = None;
            }
            self.library.action(result);
            if self.reveal_track.is_some() && self.library.playing_in_view() {
                let result = self.library.reveal_playing_categories();
                self.library.action(result);
            }
        }
        if self.library.browse.page == Page::Queue {
            if self.reveal_queue_row && !self.selected.rows.is_empty() {
                self.reveal_queue_row = false;
            }
            if self.reveal_queue_row
                && let Some(row) =
                    self.library.current_queue_row().filter(|row| *row < self.library.count())
            {
                self.reveal_queue_row = false;
                self.selected.select(row, false, false);
                self.scroll_to = Some(row);
                self.jump_revealed_track = true;
            }
            return;
        }
        if self.library.browse.page != Page::Library || self.library.browse.searching {
            return;
        }
        if self.reveal_startup_track && self.library.playing_in_view() {
            self.reveal_startup_track = false;
            self.reveal_track = Some(self.library.playing.id);
            let result = self.library.reveal_playing_categories();
            self.library.action(result);
        }
        if let Some(id) = self.reveal_track.take()
            && self.library.playing_in_view()
            && self.library.playing.id == id
            && let Some(row) = self.library.ids().iter().position(|track| *track == id)
        {
            self.selected.select(row, false, false);
            self.scroll_to = Some(row);
            self.focus_revealed_track = true;
            self.jump_revealed_track = true;
        }
    }
    fn browse_status(&mut self, ui: &mut Ui) {
        let colors = palette(ui.ctx());
        if let Some(notice) = &self.library.notice {
            let message = notice.text.clone();
            let error = notice.error;

            let text_width = (ui.available_width() - 48.0).max(40.0);
            let mut job = egui::text::LayoutJob::simple(
                message.clone(),
                FontId::proportional(12.0),
                colors.text,
                text_width,
            );
            job.wrap.max_rows = 3;
            let galley = ui.painter().layout_job(job);
            let height = (galley.size().y + 12.0).max(32.0);
            let (rect, _) =
                ui.allocate_exact_size(vec2(ui.available_width(), height), Sense::hover());
            ui.painter().rect_filled(
                rect,
                4,
                if error {
                    colors.base.lerp_to_gamma(colors.red, 0.22)
                } else {
                    colors.base.lerp_to_gamma(colors.accent, 0.2)
                },
            );
            ui.painter().rect_stroke(
                rect,
                4,
                Stroke::new(1.0, colors.line),
                egui::StrokeKind::Inside,
            );
            ui.painter().galley(
                pos2(rect.left() + 8.0, rect.center().y - galley.size().y / 2.0),
                galley,
                colors.text,
            );
            let close = Rect::from_center_size(
                pos2(rect.right() - 16.0, rect.center().y),
                vec2(26.0, 26.0),
            );
            let dismiss = ui
                .put(close, egui::Button::new("×").frame(false))
                .on_hover_text(format!("Dismiss message\n{message}"))
                .clicked();
            if dismiss {
                self.library.notice = None;
            }
        }
        if let Some(at) = self.search_at {
            if Instant::now() >= at {
                self.search_at = None;
                self.selected.clear();
                self.scroll_to = Some(0);
                let result = self.library.refresh();
                self.library.action(result);
            } else {
                ui.ctx().request_repaint_after(at.saturating_duration_since(Instant::now()));
            }
        }
    }
}
impl eframe::App for Browser {
    #[cfg(target_os = "macos")]
    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        /* send the hide to WindowServer before audio teardown blocks the main thread. */
        objc2_quartz_core::CATransaction::flush();
    }

    fn logic(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        if crate::hide_if_closing(ctx) {
            return;
        }
        #[cfg(windows)]
        if self.blurred != self.appearance.acrylic_panels
            && let Some(window) = _frame.winit_window()
        {
            use winit::platform::windows::{BackdropType, WindowExtWindows};
            self.blurred = self.appearance.acrylic_panels;
            window.set_system_backdrop(if self.blurred {
                BackdropType::TransientWindow
            } else {
                BackdropType::None
            });
        }
        #[cfg(target_os = "linux")]
        if let Some(backdrop) = &mut self.backdrop {
            backdrop.refresh();
            let blurred = backdrop.available() && self.appearance.blur_background;
            if blurred != self.blurred
                && let Some(window) = _frame.winit_window()
            {
                backdrop.apply(window, blurred);
                self.blurred = blurred;
                ctx.request_repaint();
            }
            // Wayland capability events can arrive while the interface is idle.
            if self.blurred {
                ctx.request_repaint_after(Duration::from_secs(1));
            }
        }
        /* minimized windows do not draw. dispatch native commands here so
        media keys and completions are handled on the owner thread. */
        let allow_track_refresh = self.selected.rows.is_empty() && self.search_at.is_none();
        let result = self.library.dispatch_events(ctx, allow_track_refresh);
        self.library.action(result);
    }

    fn clear_color(&self, visuals: &egui::Visuals) -> [f32; 4] {
        if self.blurred {
            [0.0; 4]
        } else {
            visuals.panel_fill.to_normalized_gamma_f32()
        }
    }

    fn ui(&mut self, ui: &mut Ui, _frame: &mut eframe::Frame) {
        let before = self.appearance;
        self.render(ui);
        if self.appearance.mode != before.mode {
            self.appearance.apply(ui.ctx());
        }
        if self.appearance != before {
            self.library.action(self.appearance.save());
            ui.ctx().request_repaint();
        }
    }
}
impl Browser {
    pub(crate) fn render(&mut self, ui: &mut Ui) {
        let colors = palette(ui.ctx());
        if self.selection_revision != self.library.browse.revision {
            self.selected.clear();
            self.revealed_track_row = None;
            self.selection_revision = self.library.browse.revision;
        }
        if self.playlist_draft.as_ref().is_some_and(|draft| {
            !self.library.ready(self.library.settings().selected)
                || draft.revision != self.library.source_revision()
        }) {
            self.playlist_draft = None;
        }
        if self.source_revision != self.library.source_revision() {
            self.source_revision = self.library.source_revision();
            self.selected.clear();
            self.category_focus = None;
            self.search_at = None;
            self.scroll_to = None;
            self.reveal_track = None;
        }
        if self.library.browse.source_changed {
            self.library.browse.source_changed = false;
            self.selected.clear();
            self.scroll_to = Some(0);
        }
        let now = Instant::now();
        /* playback events do not tick continuously. bounded repaint timers sample
        position only while playing and native window visibility while open. */
        if now.duration_since(self.player_at) >= Duration::from_millis(250) {
            self.library.update_player();
            self.player_at = now;
        }
        if self.dialogs.open.is_none()
            && self.dialogs.smart.is_none()
            && ui.input_mut(|i| {
                i.consume_key(egui::Modifiers::COMMAND | egui::Modifiers::SHIFT, egui::Key::K)
            })
        {
            self.dialogs.connections(&self.library);
        }
        if self.library.ready(self.library.settings().selected) {
            self.reveal_playback(ui);
            self.category_keyboard(ui);
        }
        if self.library.playback_state.transport_state
            == ::musikcore::PlaybackTransportState::Playing
        {
            ui.ctx().request_repaint_after(Duration::from_millis(250));
        }
        if now.duration_since(self.visualizer_at) >= Duration::from_millis(400) {
            self.visualizer_active =
                self.library.core().visualizers().is_visible().unwrap_or(false);
            self.visualizer_at = now;
        }
        if self.visualizer_active {
            ui.ctx().request_repaint_after(Duration::from_millis(400));
        }
        #[cfg(feature = "ui-tests")]
        self.apply_capture_fixture();
        let available = ui.available_rect_before_wrap();
        let blurred = self.blurred;
        let surface = |color: Color32| {
            Frame::new().fill(if blurred {
                color.gamma_multiply(0.82)
            } else {
                color
            })
        };
        egui::Panel::bottom("transport")
            .exact_size(crate::geometry::TRANSPORT_HEIGHT)
            .frame(surface(colors.panel))
            .show(ui, |ui| self.transport(ui));
        egui::Panel::top("library-tabs")
            .exact_size(tabs::BAR_HEIGHT)
            .show_separator_line(false)
            .frame(surface(colors.base))
            .show(ui, |ui| self.top_bar(ui));
        let selected = self.library.settings().selected;
        if !self.library.ready(selected) {
            egui::CentralPanel::default().frame(surface(colors.base)).show(ui, |ui| {
                let title = self.library.settings().title(selected).to_owned();
                let error = self.library.offline_reason(selected).map(str::to_owned);
                ui.style_mut().interaction.selectable_labels = false;
                let rect = Rect::from_center_size(
                    ui.max_rect().center(),
                    vec2(
                        ui.available_width().min(550.),
                        if error.is_some() {
                            105.
                        } else {
                            32.
                        },
                    ),
                );
                ui.scope_builder(
                    UiBuilder::new().max_rect(rect).layout(Layout::top_down(Align::Center)),
                    |ui| {
                        if let Some(reason) = error {
                            ui.label(
                                RichText::new(format!("{title} is disconnected")).font(bold(19.)),
                            );
                            ui.add_space(4.);
                            ui.colored_label(colors.muted, reason);
                            ui.add_space(12.);
                            self.connection_actions(ui, selected);
                        } else {
                            ui.heading(format!("Connecting to {title}…"));
                        }
                    },
                );
            });
            self.dialogs.show(ui.ctx(), &mut self.library, &mut self.appearance);
            self.library.save_changes();
            #[cfg(feature = "ui-tests")]
            self.capture.tick(ui.ctx());
            return;
        }
        let narrow = available.width() < 820.0;
        if !self.sidebar_chosen {
            self.sidebar_width = if narrow {
                154.0
            } else {
                214.0
            };
        }
        let panel = egui::Panel::left("navigation")
            .default_size(self.sidebar_width)
            .size_range(144.0..=420.0_f32.min(available.width() - 360.0))
            .resizable(true)
            .frame(surface(colors.base).inner_margin(egui::Margin::symmetric(8, 12)))
            .show(ui, |ui| self.sidebar(ui));
        let new_width = panel.response.rect.width();
        if (new_width - self.sidebar_width).abs() > 2.0 {
            self.sidebar_chosen = true;
            self.sidebar_width = new_width;
        }
        egui::CentralPanel::default()
            .frame(surface(colors.base).inner_margin(egui::Margin {
                left: 12,
                right: 12,
                top: 12,
                bottom: 8,
            }))
            .show(ui, |ui| {
                ui.spacing_mut().item_spacing.y = 0.0;
                let loading = self.library.remote_loading();
                let library = loading || self.library.browse.page == Page::Library;
                self.browse_status(ui);
                if self.library.notice.is_some() {
                    ui.add_space(7.0);
                }
                if library {
                    self.categories(ui, loading);
                    if !self.library.categories_loading() {
                        self.restore_categories = false;
                    }
                }
                self.summary_bar(ui);
                ui.add_space(5.0);
                if blurred {
                    ui.painter().rect_filled(ui.available_rect_before_wrap(), 0, colors.base);
                }
                self.tracks(ui, loading);
            });
        self.dialogs.show(ui.ctx(), &mut self.library, &mut self.appearance);
        self.library.save_changes();
        #[cfg(feature = "ui-tests")]
        self.capture.tick(ui.ctx());
    }

    fn connection_actions(&mut self, ui: &mut Ui, selected: u64) {
        let editable = selected != crate::libraries::LOCAL;
        let local = self.library.settings().local(selected).is_some();
        let edit = if local {
            "Edit Library…"
        } else {
            "Edit Connection…"
        };
        let font = egui::TextStyle::Button.resolve(ui.style());
        let label = ui.painter().layout_no_wrap(edit.into(), font, ui.visuals().text_color());
        let width = (label.size().x + 2. * MENU_HORIZONTAL_PADDING).ceil().max(110.);
        let row = if editable {
            2. * width + ui.spacing().item_spacing.x
        } else {
            width
        };
        ui.allocate_ui_with_layout(vec2(row, 28.), Layout::left_to_right(Align::Center), |ui| {
            if ui.add_sized(vec2(width, 28.), egui::Button::new("Reconnect")).clicked() {
                let result = self.library.reconnect(selected);
                self.library.action(result);
            }
            if editable && ui.add_sized(vec2(width, 28.), egui::Button::new(edit)).clicked() {
                if local {
                    self.dialogs.local_libraries(&mut self.library, selected);
                } else {
                    self.dialogs.edit_connection(&self.library, selected);
                }
            }
        });
    }
}
fn placeholder(ui: &Ui, cell: Rect, width: f32) {
    let colors = palette(ui.ctx());
    ui.painter().rect_filled(
        Rect::from_min_size(
            pos2(cell.left(), cell.center().y - 2.5),
            vec2(width.min(cell.width()), 5.0),
        ),
        2,
        colors.muted.gamma_multiply(0.27),
    );
}

fn track_placeholder(ui: &Ui, index: usize, column: Column, cell: Rect) {
    let width = match column {
        Column::Title => 48.0 + (index % 7) as f32 * 9.0,
        Column::Artist => 26.0 + ((index + 2) % 5) as f32 * 8.0,
        Column::Album | Column::Library => 30.0 + ((index + 4) % 5) as f32 * 9.0,
        Column::Number => 14.0,
        Column::Time => {
            let width = 35.0_f32.min(cell.width());
            placeholder(ui, cell.with_min_x(cell.right() - width), width);
            return;
        }
    };
    placeholder(ui, cell, width);
}

fn reduce_motion() -> bool {
    if std::env::var_os("MUSIKCUBE_REDUCED_MOTION").is_some() {
        return true;
    }
    #[cfg(target_os = "macos")]
    {
        /* one startup setting read, never a subprocess in the paint path. */
        std::process::Command::new("/usr/bin/defaults")
            .args(["read", "com.apple.universalaccess", "reduceMotion"])
            .output()
            .is_ok_and(|out| {
                out.status.success() && String::from_utf8_lossy(&out.stdout).trim() == "1"
            })
    }
    #[cfg(not(target_os = "macos"))]
    {
        false
    }
}

#[cfg(feature = "ui-tests")]
#[path = "../tests/ui/capture-browser.rs"]
mod capture_views;

#[cfg(feature = "checks")]
#[path = "../tests/ui/desktop.rs"]
pub(crate) mod desktop_checks;
