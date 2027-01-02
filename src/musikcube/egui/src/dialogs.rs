mod connections;
mod local;
mod preferences;
mod server;
use ::musikcore::LibrarySettings;

/* modal editors own their drafts. closing an editor cannot leave references into
an SDK callback, and platform directory pickers run off the UI thread. */
use crate::{
    library::Library,
    musikcore::Result,
    settings::{self, Output, Plugin, Setting, Value},
    widgets::*,
};
use eframe::egui::{self, RichText, vec2};

pub enum Editor {
    Appearance {
        blur_available: bool,
    },
    Advanced(Vec<Setting>),
    Connections(Box<connections::Manager>),
    LocalServer(server::LocalServer),
    CloseTab(u64),
    Delete(i64, String),
    AddToPlaylist {
        tracks: ::musikcore::TrackList,
        source: Option<i32>,
        selected: Option<i64>,
    },
    LocalLibraries(Box<local::Manager>),
    Equalizer {
        state: Box<::musikcore::EqualizerState>,
        preset: usize,
    },
    Visualizers {
        names: Vec<String>,
        selected: usize,
    },
    Settings(Box<SettingsEditor>),
}
pub struct SettingsEditor {
    output: Output,
    plugins: Vec<Plugin>,
    plugin: usize,
    settings: Vec<Setting>,
    enabled: bool,
    tab: usize,
}
#[derive(Default)]
pub struct Dialogs {
    pub open: Option<Editor>,
    pub smart: Option<crate::smart::Editor>,
    first_frame: bool,
    status: Option<String>,
    source_revision: u64,
}
impl Dialogs {
    pub fn new() -> Self {
        Self::default()
    }
    pub fn open(&mut self, editor: Editor) {
        self.smart = None;
        self.open = Some(editor);
        self.first_frame = true;
        self.status = None;
    }
    pub fn connections(&mut self, library: &Library) {
        self.edit_connection(library, library.settings().selected);
    }
    pub fn edit_connection(&mut self, library: &Library, id: u64) {
        self.open(Editor::Connections(Box::new(connections::Manager::new(
            library.settings(),
            Some(id),
        ))));
    }
    pub fn new_remote_library(&mut self, library: &Library) {
        self.open(Editor::Connections(Box::new(connections::Manager::new(
            library.settings(),
            None,
        ))));
    }
    pub fn local_server(&mut self, library: &mut Library) {
        match server::LocalServer::read(library.core()) {
            Ok(server) => self.open(Editor::LocalServer(server)),
            Err(e) => library.report(e, true, false),
        }
    }
    pub fn advanced(&mut self, context: &::musikcore::Context) -> Result<()> {
        self.open(Editor::Advanced(settings::advanced_settings(context)?));
        Ok(())
    }
    pub fn local_libraries(&mut self, library: &mut Library, id: u64) {
        self.open(Editor::LocalLibraries(Box::new(local::Manager::new(library, Some(id)))));
    }
    pub fn new_local_library(&mut self, library: &mut Library) {
        self.open(Editor::LocalLibraries(Box::new(local::Manager::new(library, None))));
    }
    pub fn settings(&mut self, musikcore: &::musikcore::Context) -> Result<()> {
        self.preferences(musikcore, 0)
    }
    pub fn plugins_editor(&mut self, musikcore: &::musikcore::Context) -> Result<()> {
        self.preferences(musikcore, 1)
    }
    fn preferences(&mut self, musikcore: &::musikcore::Context, tab: usize) -> Result<()> {
        let plugins = settings::plugins(musikcore)?;
        let entries = plugins
            .first()
            .map_or(Ok(Vec::new()), |p| settings::plugin_settings(musikcore, &p.id))?;
        let enabled = plugins.first().is_some_and(|p| p.enabled);
        self.open(Editor::Settings(Box::new(SettingsEditor {
            output: Output::read(musikcore)?,
            plugins,
            plugin: 0,
            settings: entries,
            enabled,
            tab,
        })));
        Ok(())
    }
    pub fn equalizer(&mut self, musikcore: &::musikcore::Context) -> Result<()> {
        let state = musikcore.equalizer().state().map_err(|e| e.to_string())?;
        self.open(Editor::Equalizer {
            state: Box::new(state),
            preset: 0,
        });
        Ok(())
    }

    pub fn visualizers(&mut self, names: Vec<String>) {
        self.open(Editor::Visualizers {
            names,
            selected: 0,
        });
    }

    pub fn show(
        &mut self,
        ctx: &egui::Context,
        library: &mut Library,
        appearance: &mut crate::appearance::Appearance,
    ) {
        library.activity.show(ctx);
        let colors = palette(ctx);
        if self.source_revision != library.source_revision() {
            self.source_revision = library.source_revision();
            /* playlist IDs are source-scoped. never confirm an old editor against
            a newly selected library after an asynchronous disconnect. */
            if matches!(self.open, Some(Editor::Delete(..) | Editor::AddToPlaylist { .. })) {
                self.open = None;
            }
        }
        if let Some(smart) = self.smart.as_mut() {
            if smart.show(ctx, library) {
                self.smart = None;
            }
            return;
        }
        let Some(mut editor) = self.open.take() else {
            return;
        };
        let title = match &editor {
            Editor::Appearance {
                ..
            } => "Appearance",
            Editor::Connections(_) => "Remote Libraries",
            Editor::CloseTab(_) => "Close tab?",
            Editor::LocalServer(_) => "Local server",
            Editor::Advanced(_) => "Advanced settings",
            Editor::Delete(..) => "Delete playlist?",
            Editor::AddToPlaylist {
                ..
            } => "Add to playlist",
            Editor::LocalLibraries(_) => "Local Libraries",
            Editor::Equalizer {
                ..
            } => "Equalizer",
            Editor::Visualizers {
                ..
            } => "Visualizers",
            Editor::Settings(_) => "Settings",
        };
        let width: f32 = match editor {
            Editor::Appearance {
                ..
            } => 300.,
            Editor::Settings(_) => 500.0,
            Editor::LocalLibraries(_) => 676.0,
            Editor::Equalizer {
                ..
            } => 312.0,
            Editor::Connections(_) => 650.,
            Editor::LocalServer(_) | Editor::Advanced(_) => 420.,
            Editor::CloseTab(_) => 368.,
            _ => 270.0,
        };
        let mut close = false;
        let first = self.first_frame;
        let enter = ctx.input(|i| i.key_pressed(egui::Key::Enter)) && !first;
        let max_width = (ctx.content_rect().width() - 70.0).max(250.0);
        let modal = editor_modal(ctx, "editor")
            .show(ctx, |ui| {
                ui.set_width(width.min(max_width));
                ui.label(RichText::new(title).font(crate::widgets::bold(20.0)));
                ui.add_space(16.0);
                let body_height = (ctx.content_rect().height() - 180.0).max(100.0);
                egui::ScrollArea::vertical()
                    .id_salt("dialog-body")
                    .max_height(body_height)
                    .auto_shrink([false, true])
                    .show(ui, |ui| {
                        match &mut editor {
                            Editor::Appearance { blur_available } => appearance.show(ui, *blur_available),
                            Editor::Connections(manager) => manager.show(ui, library.settings()),
                            Editor::LocalServer(server) => server.show(ui),
                            Editor::Advanced(fields) => preferences::fields(ui, fields),
                            Editor::CloseTab(id) => {
                                let title = library.settings().title(*id);
                                ui.label(if library.settings().local(*id).is_some() {
                                    format!("You can reopen “{title}” from Local Libraries.")
                                } else {
                                    format!("Closing this tab disconnects “{title}”. You can reopen it from Remote Libraries.")
                                });
                            }
                            Editor::Delete(_, name) => {
                                ui.label(format!("Remove “{name}” from your library?"));
                            }
                            Editor::AddToPlaylist {
                                selected,
                                source,
                                ..
                            } => {
                                ui.label("Playlist");
                                let compatible = |playlist: &::musikcore::Playlist| {
                                    playlist.kind == ::musikcore::PlaylistKind::Manual
                                        && playlist
                                            .source
                                            .as_ref()
                                            .is_none_or(|owner| *source == Some(owner.as_raw()))
                                };
                                if !library.browse.playlists.iter().any(compatible) {
                                    *selected = None;
                                    ui.label("Create a compatible manual playlist first.");
                                } else {
                                    if !library
                                        .browse
                                        .playlists
                                        .iter()
                                        .any(|p| compatible(p) && Some(p.id.as_raw()) == *selected)
                                    {
                                        *selected = library
                                            .browse
                                            .playlists
                                            .iter()
                                            .find(|p| compatible(p))
                                            .map(|playlist| playlist.id.as_raw());
                                    }
                                    egui::ComboBox::from_id_salt("playlist-target")
                                        .selected_text(selected.map_or_else(String::new, |id| {
                                            library.playlist_name(id)
                                        }))
                                        .show_ui(ui, |ui| {
                                            for playlist in library
                                                .browse
                                                .playlists
                                                .iter()
                                                .filter(|p| compatible(p))
                                            {
                                                ui.selectable_value(
                                                    selected,
                                                    Some(playlist.id.as_raw()),
                                                    &playlist.name,
                                                );
                                            }
                                        });
                                }
                            }
                            Editor::LocalLibraries(manager) => manager.show(ui, library),
                            Editor::Equalizer {
                                state,
                                preset,
                            } => {
                                ui.horizontal(|ui| {
                                    if ui.checkbox(&mut state.enabled, "Enabled").changed() {
                                        let result = library
                                            .core()
                                            .equalizer()
                                            .set_enabled(state.enabled)
                                            .map_err(|e| e.to_string());
                                        library.action(result);
                                    }
                                    let old = *preset;
                                    egui::ComboBox::from_id_salt("eq-preset")
                                        .selected_text(
                                            ["Custom", "Flat", "Warm", "Bright"][*preset],
                                        )
                                        .show_ui(ui, |ui| {
                                            for (i, name) in ["Custom", "Flat", "Warm", "Bright"]
                                                .iter()
                                                .enumerate()
                                            {
                                                ui.selectable_value(preset, i, *name);
                                            }
                                        });
                                    if old != *preset && *preset != 0 {
                                        for (i, band) in state.bands.iter_mut().enumerate() {
                                            band.gain_db = match *preset {
                                                2 => {
                                                    if i < 5 {
                                                        4.0
                                                    } else if i < 10 {
                                                        1.0
                                                    } else {
                                                        -2.0
                                                    }
                                                }
                                                3 => {
                                                    if i < 8 {
                                                        -2.0
                                                    } else if i < 13 {
                                                        1.0
                                                    } else {
                                                        4.0
                                                    }
                                                }
                                                _ => 0.0,
                                            };
                                        }
                                        let result = apply_eq(library.core(), state);
                                        library.action(result);
                                    }
                                });
                                ui.add_space(8.0);
                                let mut changed = false;
                                for bank in state.bands.chunks_mut(9) {
                                    ui.horizontal(|ui| {
                                        ui.spacing_mut().item_spacing.x = 2.0;
                                        for band in bank {
                                            ui.vertical(|ui| {
                                                ui.set_width(32.0);
                                                changed |= ui
                                                    .add_sized(
                                                        vec2(26.0, 80.0),
                                                        egui::Slider::new(
                                                            &mut band.gain_db,
                                                            -20.0..=20.0,
                                                        )
                                                        .step_by(0.5)
                                                        .show_value(false)
                                                        .vertical(),
                                                    )
                                                    .on_hover_text(format!(
                                                        "{} Hz: {:.1} dB",
                                                        band.frequency_hz, band.gain_db
                                                    ))
                                                    .changed();
                                                let label = if band.frequency_hz >= 1000 {
                                                    format!(
                                                        "{:.1}k",
                                                        band.frequency_hz as f64 / 1000.0
                                                    )
                                                } else {
                                                    band.frequency_hz.to_string()
                                                };
                                                ui.add_sized(
                                                    vec2(26.0, 14.0),
                                                    egui::Label::new(
                                                        RichText::new(label).size(10.0),
                                                    )
                                                    .halign(egui::Align::Center),
                                                );
                                            });
                                        }
                                    });
                                    ui.add_space(6.0);
                                }
                                if changed {
                                    *preset = 0;
                                    let result = apply_eq(library.core(), state);
                                    library.action(result);
                                }
                            }
                            Editor::Visualizers {
                                names,
                                selected,
                            } => {
                                if names.is_empty() {
                                    ui.label("No enabled visualizer plugins found.");
                                } else {
                                    ui.label("Visualizer");
                                    egui::ComboBox::from_id_salt("visualizer")
                                        .width(240.0)
                                        .selected_text(&names[*selected])
                                        .show_ui(ui, |ui| {
                                            for (i, name) in names.iter().enumerate() {
                                                ui.selectable_value(selected, i, name);
                                            }
                                        });
                                }
                            }
                            Editor::Settings(settings) => {
                                ui.horizontal(|ui| {
                                    ui.selectable_value(
                                        &mut settings.tab,
                                        0,
                                        RichText::new("Output").size(20.0),
                                    );
                                    ui.selectable_value(
                                        &mut settings.tab,
                                        1,
                                        RichText::new("Plugins").size(20.0),
                                    );
                                });
                                ui.add_space(12.0);
                                if settings.tab == 0 {
                                    self.output(ui, library.core(), settings);
                                } else {
                                    self.plugins(ui, library.core(), settings);
                                }
                            }
                        }
                        if let Some(status) = &self.status {
                            ui.add_space(8.0);
                            ui.colored_label(if matches!(&editor, Editor::LocalServer(_) | Editor::Connections(_) | Editor::Advanced(_)) {colors.red} else {colors.muted}, status);
                        }
                    });
                footer(ui, |ui| {
                    let pair = (ui.available_width() - 8.0) / 2.0;
                    match &mut editor {
                        Editor::CloseTab(id) => {
                            let result = if action(ui, "Close tab", true, true, pair) || enter {
                                library.close_tab(*id)
                            } else if action(ui, "Cancel", false, true, pair) {
                                Ok(())
                            } else {
                                return;
                            };
                            match result {
                                Ok(()) => close = true,
                                Err(error) => self.status = Some(error),
                            }
                        }
                        Editor::LocalLibraries(manager) => close = manager.footer(ui, library),
                        Editor::Connections(_) | Editor::LocalServer(_) | Editor::Advanced(_) => {
                            let label = "Apply";
                            let w = pair.min(118.);
                            if pair > w {
                                ui.add_space(2. * (pair - w));
                            }
                            let confirming = matches!(&editor, Editor::Connections(manager) if manager.removing);
                            if (action(ui, label, true, true, w) || enter) && !confirming {
                                let result = match &mut editor {
                                    Editor::Connections(manager) => manager.apply(library),
                                    Editor::LocalServer(server) => server.apply(library.core()),
                                    Editor::Advanced(fields) => settings::apply_advanced(library.core(), fields),
                                    _ => unreachable!(),
                                };
                                match result {
                                    Ok(()) => close = true,
                                    Err(err) => self.status = Some(err),
                                }
                            }
                            close |= action(ui, "Cancel", false, true, w) && !confirming;
                        }
                        Editor::Delete(id, _) => {
                            let enabled = !library.writing();
                            if action(ui, "Delete", true, enabled, pair) || enter && enabled {
                                match library.delete(*id) {
                                    Ok(()) => close = true,
                                    Err(error) => self.status = Some(error),
                                }
                            }
                            close |= action(ui, "Cancel", false, true, pair);
                        }
                        Editor::AddToPlaylist {
                            tracks,
                            selected,
                            ..
                        } => {
                            let enabled = !library.writing() && selected.is_some();
                            if (action(ui, "Add", true, enabled, pair) || enter && enabled)
                                && let Some(id) = selected
                            {
                                match library.append_selection(*id, tracks, true) {
                                    Ok(()) => close = true,
                                    Err(error) => self.status = Some(error),
                                }
                            }
                            close |= action(ui, "Cancel", false, true, pair);
                        }
                        Editor::Visualizers {
                            names,
                            selected,
                        } => {
                            let width = (ui.available_width() - 16.0) / 3.0;
                            if action(ui, "Open", true, !names.is_empty(), width) {
                                match library
                                    .core()
                                    .visualizers()
                                    .show(*selected)
                                    .map_err(|e| e.to_string())
                                {
                                    Ok(()) => close = true,
                                    Err(error) => self.status = Some(error),
                                }
                            }
                            if action(ui, "Hide current", false, true, width) {
                                if let Err(error) = library.core().visualizers().hide()
                                    && error.kind != ::musikcore::ErrorKind::NotFound
                                {
                                    library.action(Err(error.to_string()));
                                }
                                close = true;
                            }
                            close |= action(ui, "Cancel", false, true, width);
                        }
                        _ => {
                            ui.add_space(pair + 8.0);
                            close |= action(ui, "Close", true, true, pair);
                        }
                    }
                });
            });
        /* outside clicks keep the draft open, matching ContentDialog. Escape
        closes only when a child popup has not consumed it. */
        let escape_pressed = ctx.input(|i| i.key_pressed(egui::Key::Escape));
        if let Editor::Connections(manager) = &mut editor
            && manager.removing
        {
            if manager.confirm_removal(ctx, library.settings()) {
                self.status = None;
            }
            self.open = Some(editor);
        } else {
            if escape_pressed && modal.should_close() {
                close = match &mut editor {
                    Editor::LocalLibraries(manager) => manager.cancel(),
                    _ => true,
                };
            }
            self.open = (!close).then_some(editor);
        }
        self.first_frame = false;
    }
}
fn apply_eq(musikcore: &::musikcore::Context, state: &::musikcore::EqualizerState) -> Result<()> {
    let gains = state.bands.map(|b| b.gain_db);
    musikcore.equalizer().set_gains(&gains).map_err(|e| e.to_string())
}

fn list_panel(ui: &mut egui::Ui, id: &str, height: f32, rows: impl FnOnce(&mut egui::Ui)) {
    let colors = palette(ui.ctx());
    egui::Frame::new()
        .fill(colors.panel)
        .stroke(egui::Stroke::new(1., colors.line))
        .inner_margin(4)
        .show(ui, |ui| {
            egui::ScrollArea::vertical()
                .id_salt(id)
                .max_height(height)
                .auto_shrink([false, false])
                .show(ui, rows);
        });
}

fn library_row(
    ui: &mut egui::Ui,
    id: u64,
    title: &str,
    selected: bool,
    enabled: bool,
    open: &mut bool,
) -> egui::Response {
    let colors = palette(ui.ctx());
    ui.push_id(id, |ui| {
        ui.horizontal(|ui| {
            let row = ui.available_rect_before_wrap();
            let background = ui.painter().add(egui::Shape::Noop);
            // An unlabeled checkbox gets a square allocation based on the interaction height.
            ui.spacing_mut().interact_size.y = ui.spacing().icon_width + 4.;
            ui.spacing_mut().item_spacing.x = 2.;
            ui.add_space(2.);
            let toggle = ui
                .add_enabled(enabled, egui::Checkbox::without_text(open))
                .on_hover_text(format!("Show the {title} tab"));
            let (rect, response) =
                ui.allocate_exact_size(vec2(ui.available_width(), 28.), egui::Sense::click());
            response.widget_info(|| {
                egui::WidgetInfo::selected(egui::Role::ListBoxOption, true, selected, title)
            });
            if selected
                || toggle.hovered()
                || response.hovered()
                || toggle.has_focus()
                || response.has_focus()
            {
                let fill = if selected {
                    colors.selected
                } else {
                    colors.tile
                };
                ui.painter().set(
                    background,
                    egui::Shape::rect_filled(rect.with_min_x(row.left()), 4, fill),
                );
            }
            let text = if selected {
                colors.selection_text
            } else {
                colors.text
            };
            if clipped_text_font(
                ui.painter(),
                rect.shrink2(vec2(2., 0.)),
                title,
                text,
                egui::FontId::proportional(13.),
                false,
            ) {
                response.clone().on_hover_text(title);
            }
            response.union(toggle)
        })
        .inner
    })
    .inner
}

fn editor_modal(ctx: &egui::Context, id: &'static str) -> egui::Modal {
    let colors = palette(ctx);
    egui::Modal::new(egui::Id::unique(id))
        .frame(
            egui::Frame::new()
                .fill(colors.base)
                .stroke(egui::Stroke::new(1.0, colors.line))
                .corner_radius(8)
                .inner_margin(egui::Margin {
                    left: 24,
                    right: 24,
                    top: 20,
                    bottom: 14,
                }),
        )
        .backdrop_color(egui::Color32::from_black_alpha(80))
}

/* equal action budgets avoid a content-sized Cancel shifting the footer. */
pub(crate) fn action(
    ui: &mut egui::Ui,
    label: &str,
    primary: bool,
    enabled: bool,
    width: f32,
) -> bool {
    let colors = palette(ui.ctx());
    ui.add_enabled_ui(enabled, |ui| {
        let (rect, response) = ui.allocate_exact_size(vec2(width, 32.0), egui::Sense::click());
        response.widget_info(|| egui::WidgetInfo::labeled(egui::Role::Button, enabled, label));
        let fill = if !enabled {
            colors.tile
        } else if response.is_pointer_button_down_on() {
            if primary {
                colors.accent.lerp_to_gamma(colors.base, 0.2)
            } else {
                colors.line
            }
        } else if response.hovered() {
            if primary {
                colors.accent.lerp_to_gamma(colors.text, 0.2)
            } else {
                colors.line
            }
        } else if primary {
            colors.accent
        } else {
            colors.tile
        };
        ui.painter().rect_filled(rect, 4, fill);
        ui.painter().text(
            rect.center(),
            egui::Align2::CENTER_CENTER,
            label,
            egui::FontId::proportional(13.0),
            if !enabled {
                colors.muted.gamma_multiply(0.5)
            } else if primary {
                colors.base
            } else {
                colors.text
            },
        );
        if response.has_focus() {
            ui.painter().rect_stroke(
                rect.shrink(2.0),
                3,
                egui::Stroke::new(
                    1.0,
                    if primary {
                        colors.base
                    } else {
                        colors.text
                    },
                ),
                egui::StrokeKind::Inside,
            );
        }
        response.clicked()
    })
    .inner
}
fn footer(ui: &mut egui::Ui, content: impl FnOnce(&mut egui::Ui)) {
    let colors = palette(ui.ctx());
    ui.add_space(16.0);
    let rect = egui::Rect::from_min_size(
        egui::pos2(ui.min_rect().left() - 24.0, ui.cursor().top()),
        vec2(ui.available_width() + 48.0, 60.0),
    );
    ui.painter().with_clip_rect(ui.ctx().content_rect()).rect_filled(
        rect,
        egui::CornerRadius {
            nw: 0,
            ne: 0,
            sw: 8,
            se: 8,
        },
        colors.panel,
    );
    ui.painter()
        .line_segment([rect.left_top(), rect.right_top()], egui::Stroke::new(1.0, colors.line));
    ui.add_space(14.0);
    ui.horizontal(|ui| {
        ui.spacing_mut().item_spacing.x = 8.0;
        content(ui);
    });
}
