use super::*;
use settings::SERVER_ID;

const PORTS: [&str; 2] = ["websocket_server_port", "http_server_port"];
const LISTENERS: [&str; 2] = ["websocket_server_enabled", "http_server_enabled"];
const NUMBERS: [(&str, &str); 4] = [
    (PORTS[0], "Metadata port"),
    (PORTS[1], "Audio port"),
    ("transcoder_cache_count", "Transcoded files to keep in cache"),
    ("transcoder_max_active_count", "Maximum simultaneous transcodes"),
];
const SWITCHES: [(&str, &str); 2] =
    [("use_ipv6", "Use IPv6"), ("transcoder_synchronous", "Finish transcoding before streaming")];

pub struct LocalServer {
    fields: Vec<Setting>,
    pending: bool,
}

impl LocalServer {
    pub fn read(context: &::musikcore::Context) -> Result<Self> {
        let fields = settings::plugin_settings(context, SERVER_ID)?;
        let has = |key: &str| fields.iter().find(|s| s.key == key).map(|s| &s.value);
        if !matches!(has("password"), Some(Value::Text(_)))
            || !NUMBERS.iter().all(|(key, _)| matches!(has(key), Some(Value::Integer(_))))
            || !LISTENERS
                .into_iter()
                .chain(SWITCHES.map(|(key, _)| key))
                .all(|key| matches!(has(key), Some(Value::Boolean(_))))
        {
            return Err(
                "Server settings unavailable. Check that the Remote Server plugin is enabled."
                    .into(),
            );
        }
        Ok(Self {
            fields,
            pending: false,
        })
    }
    fn field(&mut self, key: &str) -> &mut Setting {
        self.fields.iter_mut().find(|s| s.key == key).unwrap()
    }
    pub fn show(&mut self, ui: &mut egui::Ui) {
        ui.spacing_mut().interact_size.y = 28.;
        ui.spacing_mut().item_spacing.y = 6.;
        let [ws, http] = LISTENERS.map(|key| self.field(key).value == Value::Boolean(true));
        let mut enabled = ws && http;
        if ui
            .add(
                egui::Checkbox::new(&mut enabled, "Allow incoming remote connections")
                    .indeterminate(ws != http),
            )
            .changed()
        {
            for key in LISTENERS {
                self.field(key).value = Value::Boolean(enabled);
            }
        }
        ui.add_space(4.);
        for (key, label) in NUMBERS {
            let field = self.field(key);
            connections::row(ui, 218., label, |ui| {
                ui.add(
                    egui::TextEdit::singleline(&mut field.number)
                        .desired_width(f32::INFINITY)
                        .select_on_tab(),
                );
            });
            if key == PORTS[1]
                && let Value::Text(text) = &mut self.field("password").value
            {
                connections::row(ui, 218., "Password", |ui| {
                    ui.add(
                        egui::TextEdit::singleline(text)
                            .password(true)
                            .desired_width(f32::INFINITY)
                            .select_on_tab(),
                    );
                });
            }
        }
        ui.add_space(4.);
        for (key, label) in SWITCHES {
            if let Value::Boolean(value) = &mut self.field(key).value {
                ui.checkbox(value, label);
            }
        }
    }
    pub fn apply(&mut self, context: &::musikcore::Context) -> Result<()> {
        for (key, label) in NUMBERS {
            let field = self.field(key);
            field.value = field.parsed_value(label)?;
        }
        if LISTENERS.iter().all(|key| self.field(key).value == Value::Boolean(true))
            && self.field(PORTS[0]).value.clone() == self.field(PORTS[1]).value
        {
            return Err("Choose different ports for metadata and audio streaming.".into());
        }
        let changes: Vec<_> = self
            .fields
            .iter()
            .filter(|f| f.value != f.applied)
            .map(|f| (f.key.as_str(), f.value.clone()))
            .collect();
        let mut plugins = context.plugins();
        if !changes.is_empty() {
            plugins.write_settings(SERVER_ID, &changes).map_err(|e| e.to_string())?;
            for f in &mut self.fields {
                f.applied = f.value.clone();
            }
            self.pending = true;
        }
        if self.pending {
            plugins.apply_settings(SERVER_ID).map_err(|e| {
                format!("Settings saved. Check port availability and retry Apply. {e}")
            })?;
            self.pending = false;
        }
        Ok(())
    }
}
