use eframe::egui::{self, Color32, Theme, ThemePreference};
use serde::{Deserialize, Serialize};

pub struct Palette {
    pub base: Color32,
    pub panel: Color32,
    pub tile: Color32,
    pub line: Color32,
    pub outline: Color32,
    pub accent: Color32,
    pub amber: Color32,
    pub control_selection: Color32,
    pub selected: Color32,
    pub selection_text: Color32,
    pub playing: Color32,
    pub playing_text: Color32,
    pub text: Color32,
    pub muted: Color32,
    pub drop_target: Color32,
    pub red: Color32,
}

const LIGHT: Palette = Palette {
    base: Color32::from_rgb(250, 249, 247),
    panel: Color32::from_rgb(226, 225, 220),
    tile: Color32::from_rgb(239, 238, 234),
    line: Color32::from_rgb(207, 206, 201),
    outline: Color32::from_rgb(160, 159, 156),
    accent: Color32::from_rgb(29, 62, 116),
    amber: Color32::from_rgb(146, 86, 4),
    control_selection: Color32::from_rgb(195, 216, 243),
    selected: Color32::from_rgb(0, 120, 215),
    selection_text: Color32::WHITE,
    playing: Color32::from_rgb(40, 160, 255),
    playing_text: Color32::WHITE,
    text: Color32::from_rgb(30, 31, 35),
    muted: Color32::from_rgb(83, 86, 91),
    drop_target: Color32::from_rgb(177, 70, 12),
    red: Color32::from_rgb(185, 50, 45),
};

const DARK: Palette = Palette {
    base: Color32::from_rgb(23, 23, 25),
    panel: Color32::from_rgb(33, 33, 35),
    tile: Color32::from_rgb(43, 43, 46),
    line: Color32::from_rgb(63, 64, 68),
    outline: Color32::from_rgb(99, 101, 106),
    accent: Color32::from_rgb(131, 188, 235),
    amber: Color32::from_rgb(249, 195, 93),
    control_selection: Color32::from_rgb(53, 79, 105),
    selected: Color32::from_rgb(45, 83, 118),
    selection_text: Color32::WHITE,
    playing: Color32::from_rgb(58, 105, 146),
    playing_text: Color32::WHITE,
    text: Color32::from_rgb(227, 229, 233),
    muted: Color32::from_rgb(171, 174, 182),
    drop_target: Color32::from_rgb(255, 149, 68),
    red: Color32::from_rgb(255, 109, 101),
};

const GRUVBOX: Palette = Palette {
    outline: Color32::from_rgb(102, 92, 84),
    base: Color32::from_rgb(40, 40, 40),
    panel: Color32::from_rgb(50, 48, 47),
    tile: Color32::from_rgb(60, 56, 54),
    line: Color32::from_rgb(80, 73, 69),
    accent: Color32::from_rgb(184, 187, 38),
    amber: Color32::from_rgb(250, 189, 47),
    control_selection: Color32::from_rgb(98, 99, 46),
    selected: Color32::from_rgb(98, 99, 46),
    selection_text: Color32::from_rgb(235, 219, 178),
    playing: Color32::from_rgb(250, 189, 47),
    playing_text: Color32::from_rgb(40, 40, 40),
    text: Color32::from_rgb(235, 219, 178),
    muted: Color32::from_rgb(189, 174, 147),
    drop_target: Color32::from_rgb(254, 128, 25),
    red: Color32::from_rgb(251, 73, 52),
};

#[derive(Clone, Copy, Default, PartialEq, Serialize, Deserialize)]
pub enum ThemeMode {
    #[default]
    System,
    Light,
    Dark,
    Gruvbox,
}

impl ThemeMode {
    pub fn label(self) -> &'static str {
        match self {
            Self::System => "System",
            Self::Light => "Light",
            Self::Dark => "Dark",
            Self::Gruvbox => "Gruvbox",
        }
    }
}

#[derive(Clone, Copy, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Appearance {
    pub mode: ThemeMode,
    pub flip_transport_controls: bool,
    pub peak_meter_colors: bool,
    #[cfg(windows)]
    pub acrylic_panels: bool,
    #[cfg(target_os = "linux")]
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub blur_background: bool,
}

impl Default for Appearance {
    fn default() -> Self {
        Self {
            mode: ThemeMode::System,
            flip_transport_controls: false,
            peak_meter_colors: true,
            #[cfg(windows)]
            acrylic_panels: true,
            #[cfg(target_os = "linux")]
            blur_background: false,
        }
    }
}

pub fn palette(ctx: &egui::Context) -> &'static Palette {
    if ctx.theme() == Theme::Light {
        &LIGHT
    } else if ctx
        .data(|data| data.get_temp::<bool>(egui::Id::unique("gruvbox")).unwrap_or_default())
    {
        &GRUVBOX
    } else {
        &DARK
    }
}

impl Appearance {
    pub fn load() -> Result<Self, String> {
        match std::fs::read(crate::libraries::appearance_path()) {
            Ok(bytes) => serde_json::from_slice(&bytes).map_err(|e| e.to_string()),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Self::default()),
            Err(e) => Err(e.to_string()),
        }
    }

    pub fn save(self) -> Result<(), String> {
        let path = crate::libraries::appearance_path();
        std::fs::create_dir_all(path.parent().unwrap()).map_err(|e| e.to_string())?;
        std::fs::write(path, serde_json::to_vec(&self).map_err(|e| e.to_string())?)
            .map_err(|e| e.to_string())
    }

    pub fn show(&mut self, ui: &mut egui::Ui, _blur_available: bool) {
        use ThemeMode::{Dark, Gruvbox, Light, System};
        ui.spacing_mut().item_spacing.y = 8.;
        ui.horizontal(|ui| {
            ui.label("Theme");
            ui.add_space(8.);
            egui::ComboBox::from_id_salt("theme")
                .width(ui.available_width())
                .selected_text(self.mode.label())
                .show_ui(ui, |ui| {
                    for mode in [System, Light, Dark, Gruvbox] {
                        ui.selectable_value(&mut self.mode, mode, mode.label());
                    }
                });
        });
        #[cfg(windows)]
        ui.checkbox(&mut self.acrylic_panels, "Acrylic panels");
        #[cfg(target_os = "linux")]
        if _blur_available {
            ui.checkbox(&mut self.blur_background, "Blur background");
        }
        ui.checkbox(&mut self.flip_transport_controls, "Flip transport controls");
        ui.checkbox(&mut self.peak_meter_colors, "Peak meter colors");
    }

    pub fn apply(self, ctx: &egui::Context) {
        ctx.set_theme(match self.mode {
            ThemeMode::System => ThemePreference::System,
            ThemeMode::Light => ThemePreference::Light,
            ThemeMode::Dark | ThemeMode::Gruvbox => ThemePreference::Dark,
        });
        let gruvbox = self.mode == ThemeMode::Gruvbox;
        ctx.data_mut(|data| data.insert_temp(egui::Id::unique("gruvbox"), gruvbox));
        for (theme, colors) in [
            (Theme::Light, &LIGHT),
            (
                Theme::Dark,
                if gruvbox {
                    &GRUVBOX
                } else {
                    &DARK
                },
            ),
        ] {
            let mut visuals = theme.default_visuals();
            visuals.panel_fill = colors.base;
            visuals.window_fill = colors.base;
            visuals.extreme_bg_color = colors.panel;
            visuals.override_text_color = Some(colors.text);
            visuals.weak_text_color = Some(colors.muted);
            visuals.selection.bg_fill = colors.control_selection;
            visuals.selection.stroke = egui::Stroke::new(1.0, colors.text);
            visuals.widgets.inactive.bg_fill = colors.tile;
            visuals.widgets.inactive.weak_bg_fill = colors.tile;
            visuals.widgets.inactive.bg_stroke = egui::Stroke::new(1.0, colors.line);
            visuals.widgets.hovered.bg_fill = colors.line;
            visuals.widgets.hovered.weak_bg_fill = colors.line;
            let active = &mut visuals.widgets.active;
            if theme == Theme::Light {
                active.bg_fill = colors.line;
                active.weak_bg_fill = colors.line;
                active.fg_stroke = egui::Stroke::new(1.0, colors.text);
            } else {
                active.bg_fill = colors.accent;
                active.fg_stroke = egui::Stroke::new(1.0, colors.base);
            }
            visuals.window_stroke = egui::Stroke::new(1.0, colors.line);
            visuals.window_corner_radius = 8.into();
            visuals.handle_shape = egui::style::HandleShape::Circle;
            visuals.slider_trailing_fill = true;
            ctx.set_visuals_of(theme, visuals);
        }
    }
}
