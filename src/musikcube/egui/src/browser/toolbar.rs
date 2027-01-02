use super::*;

impl Browser {
    fn tab_action(&mut self, action: tabs::Action) {
        let result = match action {
            tabs::Action::Edit(id) if self.library.settings().remote(id).is_none() => {
                return self.dialogs.local_libraries(&mut self.library, id);
            }
            tabs::Action::Edit(id) => return self.dialogs.edit_connection(&self.library, id),
            tabs::Action::NewLocal => return self.dialogs.new_local_library(&mut self.library),
            tabs::Action::NewRemote => return self.dialogs.new_remote_library(&self.library),
            tabs::Action::Close(id) => return self.dialogs.open(Editor::CloseTab(id)),
            tabs::Action::Move(from, to) => return self.library.move_tab(from, to),
            tabs::Action::Select(id) => self.library.select_tab(id),
            tabs::Action::Disconnect(id) => self.library.disconnect(id),
            tabs::Action::Reconnect(id) => self.library.reconnect(id),
            tabs::Action::TogglePlayback(id) => self.library.toggle_server_playback(id),
        };
        self.library.action(result);
    }

    pub(super) fn top_bar(&mut self, ui: &mut Ui) {
        let colors = palette(ui.ctx());
        let strip = ui.available_rect_before_wrap();
        const TOOL: f32 = 26.;
        const GAP: f32 = 5.;
        const MARGIN: f32 = 8.;
        let p = ui.painter();
        p.rect_filled(strip.with_min_y(strip.bottom() - tabs::INSET), 0, colors.tile);
        ui.spacing_mut().interact_size.y = tabs::TRACK_HEIGHT;
        ui.horizontal(|ui| {
            ui.spacing_mut().item_spacing.x = GAP;
            ui.add_space(MARGIN);
            let width = ui.available_width() - 2. * (TOOL + GAP) - MARGIN;
            if let Some(action) =
                self.tabs.show(ui, &self.library, self.reduced_motion, width, strip)
            {
                self.tab_action(action);
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                ui.add_space(MARGIN);
                let settings =
                    icon_button_size(ui, Icon::Settings, "Settings", false, vec2(TOOL, TOOL));
                egui::Popup::menu(&settings).show(|ui| {
                    ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
                    ui.set_min_width(182.);
                    #[cfg(target_os = "linux")]
                    let blur_available =
                        self.backdrop.as_ref().is_some_and(crate::backdrop::Backdrop::available);
                    #[cfg(not(target_os = "linux"))]
                    let blur_available = false;
                    self.appearance.menu(ui, blur_available);
                    if ui.button("Audio settings…").clicked() {
                        let result = self.dialogs.settings(self.library.core());
                        self.library.action(result);
                    }
                    #[cfg(unix)]
                    {
                        let mut enabled = self.library.daemon_mode();
                        if ui
                            .checkbox(&mut enabled, "Use local daemon")
                            .on_hover_text(
                                "Start musikcubed and keep playing after this window closes.",
                            )
                            .changed()
                        {
                            let result = self.library.set_daemon_mode(enabled);
                            self.library.action(result);
                        }
                    }
                    if ui
                        .add_enabled(
                            !self.library.daemon_mode(),
                            egui::Button::new("Server settings…"),
                        )
                        .clicked()
                    {
                        self.dialogs.local_server(&mut self.library);
                    }
                    if ui.button("Advanced settings…").clicked() {
                        let result = self.dialogs.advanced(self.library.core());
                        self.library.action(result);
                    }
                    if ui.button("Plugins…").clicked() {
                        let result = self.dialogs.plugins_editor(self.library.core());
                        self.library.action(result);
                    }
                    let selected = self.library.settings().selected;
                    if ui.button("Local Libraries…").clicked() {
                        self.dialogs.local_libraries(&mut self.library, selected);
                    }
                    if ui.button("Remote Libraries…").clicked() {
                        self.dialogs.connections(&self.library);
                    }
                    if ui.button("Activity log…").clicked() {
                        self.library.activity.open();
                    }
                    ui.separator();
                    ui.add_enabled_ui(self.library.local_state(selected).is_some(), |ui| {
                        if ui.button("Scan library").clicked() {
                            let result = self.library.scan_local(selected);
                            self.library.action(result);
                        }
                        if ui.button("Stop scan").clicked() {
                            let result = self.library.cancel_local_scan(selected);
                            self.library.action(result);
                        }
                    });
                });
                if icon_button_size(
                    ui,
                    Icon::Equalizer,
                    "Equalizer",
                    matches!(self.dialogs.open, Some(Editor::Equalizer { .. })),
                    vec2(TOOL, TOOL),
                )
                .clicked()
                {
                    let result = self.dialogs.equalizer(self.library.core());
                    self.library.action(result);
                }
            });
        });
    }
}
