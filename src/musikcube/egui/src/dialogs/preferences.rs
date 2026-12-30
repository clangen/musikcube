use super::*;

impl Dialogs {
    pub(super) fn output(
        &mut self,
        ui: &mut egui::Ui,
        core: &::musikcore::Context,
        settings: &mut SettingsEditor,
    ) {
        let output = &mut settings.output;
        ui.label("Output driver (applies immediately)");
        let old = output.driver.clone();
        egui::ComboBox::from_id_salt("output-driver")
            .width(300.0)
            .selected_text(&output.driver)
            .show_ui(ui, |ui| {
                for name in &output.drivers {
                    ui.selectable_value(&mut output.driver, name.clone(), name);
                }
            });
        if old != output.driver {
            let result = core
                .output()
                .select_driver(&output.driver)
                .map_err(|e| e.to_string())
                .and_then(|()| core.output().reload().map_err(|e| e.to_string()))
                .and_then(|()| {
                    *output = Output::read(core)?;
                    Ok(())
                });
            if let Err(error) = result {
                self.status = Some(error);
            }
        }
        ui.add_space(8.0);
        ui.label("Output device");
        let label = output
            .devices
            .iter()
            .find(|d| Some(d.id.as_str()) == output.device.as_deref())
            .map_or("System default", |d| d.name.as_str());
        egui::ComboBox::from_id_salt("output-device").width(300.0).selected_text(label).show_ui(
            ui,
            |ui| {
                ui.selectable_value(&mut output.device, None, "System default");
                for device in &output.devices {
                    ui.selectable_value(&mut output.device, Some(device.id.clone()), &device.name);
                }
            },
        );
        ui.add_space(8.0);
        ui.label("Transitions (applies immediately)");
        let previous_transport = output.transport;
        egui::ComboBox::from_id_salt("transport")
            .width(300.0)
            .selected_text(if output.transport == ::musikcore::OutputTransport::Gapless {
                "Gapless"
            } else {
                "Crossfade"
            })
            .show_ui(ui, |ui| {
                ui.selectable_value(
                    &mut output.transport,
                    ::musikcore::OutputTransport::Gapless,
                    "Gapless",
                );
                ui.selectable_value(
                    &mut output.transport,
                    ::musikcore::OutputTransport::Crossfade,
                    "Crossfade",
                );
            });
        ui.add_space(8.0);
        if output.transport != previous_transport {
            let result = core.output().set_transport(output.transport).map_err(|e| e.to_string());
            match result {
                Ok(()) => {
                    self.status = core.output().reload().map_err(|e| e.to_string()).err();
                }
                Err(error) => {
                    output.transport = previous_transport;
                    self.status = Some(error);
                }
            }
        }
        if ui.button("Apply output device").clicked() {
            use ::musikcore::OutputDeviceSelection;
            let device = output
                .device
                .as_deref()
                .map_or(OutputDeviceSelection::SystemDefault, OutputDeviceSelection::Device);
            let result =
                core.output().select_device(&output.driver, device).map_err(|e| e.to_string());
            self.status = Some(result.err().unwrap_or_else(|| "Output device applied.".into()));
        }
    }
    pub(super) fn plugins(
        &mut self,
        ui: &mut egui::Ui,
        musikcore: &::musikcore::Context,
        settings: &mut SettingsEditor,
    ) {
        let colors = palette(ui.ctx());
        ui.label("Installed plugin");
        if settings.plugins.is_empty() {
            ui.label("No plugins found.");
            return;
        }
        fn label(plugin: &::musikcore::PluginInfo) -> &str {
            if plugin.name.is_empty() {
                &plugin.filename
            } else {
                &plugin.name
            }
        }
        let old = settings.plugin;
        egui::ComboBox::from_id_salt("plugin")
            .width(ui.available_width())
            .selected_text(label(&settings.plugins[settings.plugin]))
            .show_ui(ui, |ui| {
                for (i, plugin) in settings.plugins.iter().enumerate() {
                    ui.selectable_value(&mut settings.plugin, i, label(plugin));
                }
            });
        if old != settings.plugin {
            let plugin = &settings.plugins[settings.plugin];
            settings.enabled = plugin.enabled;
            match settings::plugin_settings(musikcore, &plugin.id) {
                Ok(values) => settings.settings = values,
                Err(error) => {
                    settings.settings.clear();
                    self.status = Some(error);
                }
            }
        }
        ui.add_space(8.0);
        ui.checkbox(&mut settings.enabled, "Enabled");
        let plugin = &settings.plugins[settings.plugin];
        if !plugin.version.is_empty() {
            ui.label(
                RichText::new(format!("{} · {}", plugin.version, plugin.filename))
                    .small()
                    .color(colors.muted),
            );
        }
        ui.add_space(8.0);
        fields(ui, &mut settings.settings);
        if settings.settings.is_empty() {
            ui.label("This plugin exposes no settings schema.");
        }
        if ui.button("Apply plugin settings").clicked() {
            let changed = settings.enabled != settings.plugins[settings.plugin].enabled;
            let result = settings::apply_plugin(
                musikcore,
                &mut settings.plugins[settings.plugin],
                &mut settings.settings,
                settings.enabled,
            );
            self.status = Some(match result {
                Err(error) => error,
                Ok(()) if changed => {
                    "Settings applied. Plugin availability changes take effect after restart."
                        .into()
                }
                _ => "Plugin settings applied.".into(),
            });
        }
    }
}

pub(super) fn fields(ui: &mut egui::Ui, fields: &mut [Setting]) {
    let width = ui.available_width() * 0.48;
    ui.scope(|ui| {
        ui.spacing_mut().interact_size.y = 24.;
        ui.spacing_mut().item_spacing.y = 4.;
        for i in 0..fields.len() {
            let (previous, rest) = fields.split_at_mut(i);
            let field = &mut rest[0];
            let enabled = field.enabled_by.as_ref().is_none_or(|key| {
                previous.iter().any(|f| f.key == *key && f.value == Value::Boolean(true))
            });
            ui.push_id(&field.key, |ui| {
                ui.add_enabled_ui(enabled, |ui| match &mut field.value {
                    Value::Boolean(checked) => {
                        ui.checkbox(checked, &field.label);
                    }
                    Value::Integer(_) | Value::Number(_) => {
                        connections::row(ui, width, &field.label, |ui| {
                            ui.add(
                                egui::TextEdit::singleline(&mut field.number)
                                    .desired_width(f32::INFINITY)
                                    .select_on_tab(),
                            );
                        });
                    }
                    Value::Text(text) => connections::row(ui, width, &field.label, |ui| {
                        if field.choices.is_empty() {
                            ui.add(
                                egui::TextEdit::singleline(text)
                                    .password(field.masked)
                                    .desired_width(f32::INFINITY)
                                    .select_on_tab(),
                            );
                        } else {
                            egui::ComboBox::from_id_salt("choice")
                                .selected_text(text.as_str())
                                .show_ui(ui, |ui| {
                                    for choice in &field.choices {
                                        ui.selectable_value(text, choice.clone(), choice);
                                    }
                                });
                        }
                    }),
                });
            });
        }
    });
}

#[test]
fn schema_editor_displays_choices_and_masks_passwords() {
    use ::musikcore::PluginSetting;
    let text = |key: &str, value: &str, choices| {
        Setting::from(PluginSetting {
            key: key.into(),
            value: Value::Text(value.into()),
            minimum: 0.,
            maximum: 0.,
            precision: 0,
            choices,
            allow_empty: true,
        })
    };
    let mut rows = [
        text("password", "sample-secret", vec![]),
        text("format", "FLAC", vec!["FLAC".into(), "MP3".into()]),
    ];
    let ctx = egui::Context::default();
    let mut output = ctx.run_ui(Default::default(), |ui| fields(ui, &mut rows));
    /* This headless test inspects text without a renderer to upload textures. */
    output.textures_delta.clear();
    let painted: Vec<_> = output
        .shapes
        .iter()
        .filter_map(|shape| match &shape.shape {
            egui::Shape::Text(t) => Some(t.galley.job.text.as_str()),
            _ => None,
        })
        .collect();
    assert!(painted.contains(&"FLAC"));
    assert!(painted.contains(&"password"));
    assert!(!painted.contains(&"sample-secret"));
}
