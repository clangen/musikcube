use super::*;
use crate::libraries::{BITRATES, Encoder, LOCAL, Server, Streaming, next_id};
use egui::{Align, Layout, Ui};

pub struct Manager {
    settings: LibrarySettings,
    row: usize,
    next_id: u64,
    pub(super) removing: bool,
    focus_name: bool,
    ports: std::collections::HashMap<u64, [String; 2]>,
}

impl Manager {
    pub fn new(settings: &LibrarySettings, selected: Option<u64>) -> Self {
        let mut editor = Self {
            settings: settings.clone(),
            row: settings.servers.iter().position(|s| Some(s.id) == selected).unwrap_or(0),
            next_id: next_id(settings),
            removing: false,
            focus_name: selected != Some(LOCAL),
            ports: Default::default(),
        };
        if selected.is_none() || settings.servers.is_empty() {
            editor.add();
        }
        editor
    }

    fn add(&mut self) {
        let id = self.next_id;
        self.next_id = self.next_id.saturating_add(1);
        self.row = self.settings.servers.len();
        self.settings.servers.push(Server {
            id,
            host: "localhost".into(),
            ..Default::default()
        });
        self.settings.set_open(id, true);
        self.focus_name = true;
    }

    pub fn request_removal(&mut self) {
        self.removing = !self.settings.servers.is_empty();
    }

    fn list(&mut self, ui: &mut Ui) {
        let colors = palette(ui.ctx());
        ui.spacing_mut().interact_size.y = 28.;
        egui::Frame::new()
            .fill(colors.panel)
            .stroke(egui::Stroke::new(1., colors.line))
            .inner_margin(4)
            .show(ui, |ui| {
                egui::ScrollArea::vertical()
                    .id_salt("connections-list")
                    .max_height(220.)
                    .auto_shrink([false, false])
                    .show(ui, |ui| {
                        for i in 0..self.settings.servers.len() {
                            let id = self.settings.servers[i].id;
                            let mut checked = self.settings.tabs.contains(&id);
                            ui.push_id(id, |ui| {
                                ui.horizontal(|ui| {
                                    let title = self.settings.title(id);
                                    let row = ui.available_rect_before_wrap();
                                    let background = ui.painter().add(egui::Shape::Noop);
                                    ui.add_space(6.);
                                    let toggle = ui
                                        .checkbox(&mut checked, "")
                                        .on_hover_text(format!("Show the {title} tab"));
                                    let (rect, response) = ui.allocate_exact_size(
                                        vec2(ui.available_width(), 28.),
                                        egui::Sense::click(),
                                    );
                                    response.widget_info(|| {
                                        egui::WidgetInfo::selected(
                                            egui::Role::ListBoxOption,
                                            true,
                                            self.row == i,
                                            title,
                                        )
                                    });
                                    let selected = self.row == i;
                                    if selected
                                        || toggle.hovered()
                                        || response.hovered()
                                        || toggle.has_focus()
                                        || response.has_focus()
                                    {
                                        ui.painter().set(
                                            background,
                                            egui::Shape::rect_filled(
                                                rect.with_min_x(row.left()),
                                                4,
                                                if selected {
                                                    colors.selected
                                                } else {
                                                    colors.tile
                                                },
                                            ),
                                        );
                                    }
                                    if clipped_text_font(
                                        ui.painter(),
                                        rect.shrink2(vec2(3., 0.)),
                                        title,
                                        if selected {
                                            colors.selection_text
                                        } else {
                                            colors.text
                                        },
                                        egui::FontId::proportional(13.),
                                        false,
                                    ) {
                                        response.clone().on_hover_text(title);
                                    }
                                    if response.clicked() || toggle.changed() {
                                        self.row = i;
                                    }
                                    if self.focus_name && i == self.row {
                                        response.scroll_to_me(None);
                                    }
                                    if toggle.changed() {
                                        self.settings.set_open(id, checked);
                                    }
                                })
                            });
                        }
                    });
            });
        ui.add_space(6.);
        ui.horizontal(|ui| {
            ui.spacing_mut().item_spacing.x = 8.;
            let w = (ui.available_width() - 8.) / 2.;
            if action(ui, "New", false, true, w) {
                self.add();
            }
            if action(ui, "Remove…", false, !self.settings.servers.is_empty(), w) {
                self.request_removal();
            }
        });
    }

    pub fn show(&mut self, ui: &mut Ui, saved: &LibrarySettings) {
        let colors = palette(ui.ctx());
        ui.horizontal_top(|ui| {
            ui.allocate_ui_with_layout(vec2(204., 276.), Layout::top_down(Align::Min), |ui| {
                self.list(ui)
            });
            ui.add_space(6.);
            ui.vertical(|ui| {
                if let Some(server) = self.settings.servers.get_mut(self.row) {
                    let ports = self.ports.entry(server.id).or_insert_with(|| {
                        [server.metadata_port.to_string(), server.audio_port.to_string()]
                    });
                    ui.push_id(server.id, |ui| {
                        fields(
                            ui,
                            server,
                            ports,
                            std::mem::take(&mut self.focus_name),
                            saved.remote(server.id),
                        )
                    });
                } else {
                    ui.add_space(108.);
                    ui.vertical_centered(|ui| {
                        ui.label(RichText::new("No connections").strong());
                        ui.colored_label(colors.muted, "Choose New to add a server.");
                    });
                }
            });
        });
        ui.add_space(6.);
        #[cfg(not(windows))]
        ui.colored_label(colors.muted, "Passwords are saved as plain text.");
    }

    pub(super) fn confirm_removal(&mut self, ctx: &egui::Context, saved: &LibrarySettings) -> bool {
        let colors = palette(ctx);
        let server = &self.settings.servers[self.row];
        let mut remove = false;
        let mut cancel = false;
        let prompt = editor_modal(ctx, "remove-connection").show(ctx, |ui| {
            ui.set_width(332.);
            let name = server.title();
            let heading = if name.is_empty() {
                "Remove connection?".to_owned()
            } else {
                format!("Remove “{name}”?")
            };
            ui.add(egui::Label::new(RichText::new(heading).font(bold(20.))).truncate());
            ui.add_space(12.);
            ui.label(if saved.tabs.contains(&server.id) {
                "Clicking Apply will close this tab and remove the saved connection and password."
            } else if saved.remote(server.id).is_some() {
                "Clicking Apply will remove this connection and its saved password."
            } else {
                "Discard the settings for this new connection?"
            });
            footer(ui, |ui| {
                let width = (ui.available_width() - 8.) / 2.;
                let label = RichText::new("Remove")
                    .color(colors.red.lerp_to_gamma(colors.text, 0.4))
                    .size(13.);
                remove = ui
                    .add_sized(
                        vec2(width, 32.),
                        egui::Button::new(label).corner_radius(4).stroke(egui::Stroke::NONE),
                    )
                    .clicked();
                cancel = action(ui, "Cancel", false, true, width);
            });
        });
        if remove {
            let server = self.settings.servers.remove(self.row);
            self.settings.set_open(server.id, false);
            self.ports.remove(&server.id);
            self.row = self.row.min(self.settings.servers.len().saturating_sub(1));
        }
        if remove || cancel || prompt.should_close() {
            self.removing = false;
            ctx.request_repaint();
        }
        remove
    }

    pub fn apply(&self, library: &mut Library) -> Result<()> {
        let mut settings = self.settings.clone();
        for server in &mut settings.servers {
            server.host = server.host.trim().to_owned();
            server.name = server.name.trim().to_owned();
            if !server.tls {
                server.allow_untrusted = false;
            }
        }
        if settings.tabs.contains(&library.settings().selected) {
            settings.selected = library.settings().selected;
        }
        library.apply_settings(settings, false)
    }
}

pub(super) fn row(ui: &mut Ui, width: f32, title: &str, contents: impl FnOnce(&mut Ui)) {
    ui.horizontal(|ui| {
        ui.spacing_mut().item_spacing.x = 10.;
        ui.allocate_ui_with_layout(vec2(width, 28.), Layout::right_to_left(Align::Center), |ui| {
            ui.label(title);
        });
        contents(ui);
    });
}

fn choice<T: Copy + PartialEq>(
    ui: &mut Ui,
    id: &str,
    width: f32,
    value: &mut T,
    items: &[(T, &str)],
) {
    let selected = items.iter().find(|(v, _)| v == value).unwrap().1;
    egui::ComboBox::from_id_salt(id).width(width).selected_text(selected).show_ui(ui, |ui| {
        for &(v, label) in items {
            ui.selectable_value(value, v, label);
        }
    });
}

fn fields(
    ui: &mut Ui,
    s: &mut Server,
    ports: &mut [String; 2],
    focus: bool,
    saved: Option<&Server>,
) {
    let identity = s.identity();
    let stored_local = s.connect_local;
    ui.spacing_mut().interact_size.y = 28.;
    ui.spacing_mut().item_spacing.y = 6.;
    let width = 88.;
    row(ui, width, "Name", |ui| {
        let r = ui.add(
            egui::TextEdit::singleline(&mut s.name)
                .hint_text("Defaults to host")
                .desired_width(f32::INFINITY)
                .select_on_tab(),
        );
        if focus {
            r.request_focus();
        }
    });
    ui.add_enabled_ui(!s.connect_local, |ui| {
        row(ui, width, "Host", |ui| {
            ui.add(
                egui::TextEdit::singleline(&mut s.host)
                    .desired_width(f32::INFINITY)
                    .select_on_tab(),
            );
        });
        row(ui, width, "Password", |ui| {
            ui.add_enabled(
                !s.connect_local,
                egui::TextEdit::singleline(&mut s.password)
                    .password(true)
                    .hint_text("Optional")
                    .desired_width(f32::INFINITY)
                    .select_on_tab(),
            );
        });
        row(ui, width, "WebSocket", |ui| {
            let port_width = (ui.available_width() - 54.) / 2.;
            ui.add_sized(
                vec2(port_width, 28.),
                egui::TextEdit::singleline(&mut ports[0]).select_on_tab(),
            );
            ui.label("Audio");
            ui.add_sized(
                vec2(ui.available_width(), 28.),
                egui::TextEdit::singleline(&mut ports[1]).select_on_tab(),
            );
            s.metadata_port = ports[0].trim().parse().unwrap_or_default();
            s.audio_port = ports[1].trim().parse().unwrap_or_default();
        });
    });
    ui.add_enabled_ui(!s.control_playback_on_server, |ui| {
        row(ui, width, "Streaming", |ui| {
            choice(
                ui,
                "mode",
                ui.available_width(),
                &mut s.streaming,
                &[
                    (Streaming::Original, "Original"),
                    (Streaming::Unrecognized, "Transcode unrecognized formats"),
                    (Streaming::Always, "Always transcode"),
                ],
            );
        });
        row(ui, width, "Encoder", |ui| {
            ui.add_enabled_ui(s.streaming != Streaming::Original, |ui| {
                choice(
                    ui,
                    "codec",
                    if s.encoder == Encoder::Flac {
                        ui.available_width()
                    } else {
                        ui.available_width() - 120.
                    },
                    &mut s.encoder,
                    &[
                        (Encoder::Mp3, "MP3"),
                        (Encoder::Opus, "Opus"),
                        (Encoder::Vorbis, "Ogg Vorbis"),
                        (Encoder::Flac, "FLAC (lossless)"),
                        (Encoder::Aac, "AAC"),
                    ],
                );
                if s.encoder != Encoder::Flac {
                    egui::ComboBox::from_id_salt("bitrate")
                        .width(ui.available_width())
                        .selected_text(format!("{} kbps", s.bitrate))
                        .show_ui(ui, |ui| {
                            for rate in BITRATES {
                                ui.selectable_value(&mut s.bitrate, rate, format!("{rate} kbps"));
                            }
                        });
                }
            });
        });
    });
    ui.horizontal(|ui| {
        ui.add_space(width + 10.);
        ui.add_enabled(!s.connect_local, egui::Checkbox::new(&mut s.tls, "Use TLS"));
        ui.add_space(12.);
        ui.checkbox(&mut s.connect_local, "Use local server settings");
    });
    if stored_local != s.connect_local || identity != s.identity() {
        s.endpoint_changed(saved);
    }
    ui.horizontal(|ui| {
        ui.add_space(width + 10.);
        ui.vertical(|ui| {
            if s.tls && !s.connect_local {
                ui.checkbox(&mut s.allow_untrusted, "Allow untrusted audio certificate");
            }
            ui.checkbox(&mut s.control_playback_on_server, "Control playback on server");
        });
    });
}
