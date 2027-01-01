#![cfg_attr(
    all(target_os = "windows", not(debug_assertions), not(feature = "checks")),
    windows_subsystem = "windows"
)]

mod activity_log;
mod app_icon;
mod appearance;
mod artwork;
#[cfg(target_os = "linux")]
mod backdrop;
mod browser;
#[cfg(unix)]
mod daemon;
mod dialogs;
mod geometry;
mod icons;
mod libraries;
mod library;
mod model;
mod musikcore;
#[cfg(any(not(target_os = "windows"), test))]
#[path = "../runtime-layout.rs"]
mod runtime_layout;
mod runtime_paths;
mod settings;
mod smart;
mod widgets;

use eframe::egui::{self, Color32, RichText};
use musikcore::{Result, Runtime, Snapshot, Wake};
use std::{
    env,
    path::Path,
    thread,
    time::{Duration, Instant},
};
use widgets::TextEditExt;

fn state_name(state: ::musikcore::PlayerState) -> &'static str {
    match state {
        ::musikcore::PlayerState::Stopped => "Stopped",
        ::musikcore::PlayerState::Buffering => "Buffering",
        ::musikcore::PlayerState::Playing => "Playing",
        ::musikcore::PlayerState::Paused => "Paused",
        ::musikcore::PlayerState::Finished => "Finished",
        ::musikcore::PlayerState::Failed => "Failed",
        _ => "Unknown",
    }
}

struct PlayerWindow {
    musikcore: Runtime,
    source: String,
    snapshot: Snapshot,
    seek: f64,
    error: Option<String>,
}

impl PlayerWindow {
    fn new(context: &egui::Context, plugins: &Path, source: String) -> Result<Self> {
        let musikcore = Runtime::new(plugins, ui_wake(context))?;
        let snapshot = musikcore.snapshot()?;
        Ok(Self {
            musikcore,
            source,
            snapshot,
            seek: 0.0,
            error: None,
        })
    }

    fn perform(&mut self, result: Result<()>) {
        self.error = result.err();
        if let Ok(snapshot) = self.musikcore.snapshot() {
            self.snapshot = snapshot;
        }
    }
}

#[cfg(target_os = "macos")]
fn disable_window_animation(cc: &eframe::CreationContext<'_>) {
    use objc2_app_kit::{NSView, NSWindowAnimationBehavior};
    use raw_window_handle::{HasWindowHandle, RawWindowHandle};

    if let Ok(handle) = cc.window_handle()
        && let RawWindowHandle::AppKit(handle) = handle.as_raw()
    {
        /* eframe lends us its live NSView on the main thread during creation. */
        let view = unsafe { handle.ns_view.cast::<NSView>().as_ref() };
        if let Some(window) = view.window() {
            /* a close animation would stall while audio fades on exit. */
            unsafe { window.setAnimationBehavior(NSWindowAnimationBehavior::None) };
        }
    }
}

fn hide_if_closing(ctx: &egui::Context) -> bool {
    let closing = ctx.input(|input| input.viewport().close_requested());
    if closing {
        ctx.send_viewport_cmd(egui::ViewportCommand::Visible(false));
    }
    closing
}

impl eframe::App for PlayerWindow {
    #[cfg(target_os = "macos")]
    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        /* send the hide to WindowServer before audio teardown blocks the main thread. */
        objc2_quartz_core::CATransaction::flush();
    }

    fn logic(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        if hide_if_closing(ctx) {
            return;
        }
        if let Err(error) = self.musikcore.dispatch() {
            self.error = Some(error);
        }
        if let Some(snapshot) = self.musikcore.notification() {
            self.snapshot = snapshot;
        }
    }

    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        egui::CentralPanel::default().show(ui, |ui| {
            ui.add_space(12.0);
            ui.heading(RichText::new("musikcube").size(36.0));
            ui.add_space(12.0);
            ui.label("File path or URL");
            let source = ui.add_sized(
                [ui.available_width(), 28.0],
                egui::TextEdit::singleline(&mut self.source).select_on_tab(),
            );
            ui.add_space(10.0);

            let state = self.snapshot.state;
            let suspended = state == ::musikcore::PlayerState::Paused;
            let active = suspended || state == ::musikcore::PlayerState::Playing;
            let enter =
                source.lost_focus() && ui.input(|input| input.key_pressed(egui::Key::Enter));
            ui.horizontal(|ui| {
                let play =
                    ui.add_enabled(!self.source.is_empty(), egui::Button::new("Play source"));
                if play.clicked() || (enter && !self.source.is_empty()) {
                    self.perform(self.musikcore.play(&self.source));
                }
                let toggle = if suspended {
                    "Resume"
                } else {
                    "Pause"
                };
                if ui.add_enabled(active, egui::Button::new(toggle)).clicked() {
                    self.perform(if suspended {
                        self.musikcore.resume()
                    } else {
                        self.musikcore.pause()
                    });
                }
                if ui
                    .add_enabled(
                        active || state == ::musikcore::PlayerState::Buffering,
                        egui::Button::new("Stop"),
                    )
                    .clicked()
                {
                    self.perform(self.musikcore.stop());
                }
            });

            ui.add_space(18.0);
            let color = if self.snapshot.state == ::musikcore::PlayerState::Failed {
                Color32::LIGHT_RED
            } else {
                Color32::from_rgb(116, 219, 188)
            };
            ui.label(RichText::new(state_name(self.snapshot.state)).size(21.0).color(color));
            ui.add_space(8.0);

            ui.horizontal(|ui| {
                ui.label("Seek to");
                ui.add(
                    egui::DragValue::new(&mut self.seek)
                        .speed(0.1)
                        .range(0.0..=f64::MAX)
                        .suffix(" s"),
                );
                if ui.add_enabled(active, egui::Button::new("Seek")).clicked() {
                    self.perform(self.musikcore.seek(self.seek));
                }
                if self.snapshot.duration.is_some() {
                    ui.label(format!("Duration {:.1} s", self.snapshot.duration.unwrap_or(0.0)));
                }
            });
            if let Some(error) = &self.error {
                ui.colored_label(Color32::LIGHT_RED, error);
            }
        });
    }
}

fn smoke(plugins: &Path, uri: &str) -> Result<()> {
    let mut musikcore = Runtime::new(plugins, Wake::Thread(thread::current()))?;
    musikcore.play(uri)?;

    /* unpark retains a wakeup that arrives before park_timeout. */
    let deadline = Instant::now() + Duration::from_secs(12);
    loop {
        musikcore.dispatch()?;
        if let Some(snapshot) = musikcore.notification() {
            println!("{}", state_name(snapshot.state));
            if snapshot.state == ::musikcore::PlayerState::Finished {
                return musikcore.close();
            }
            if snapshot.state == ::musikcore::PlayerState::Failed {
                return Err("musikcore reported playback failure".into());
            }
        }
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err("Timed out waiting for playback to finish".into());
        }
        thread::park_timeout(remaining);
    }
}

fn main() -> Result<()> {
    let plugins = runtime_paths::plugins()?;
    if !plugins.is_dir() {
        return Err(format!(
            "Plugin directory not found: {}. Set MUSIKCORE_PLUGIN_DIR to the staged SDK plugins directory.",
            plugins.display()
        ));
    }
    let mut args = env::args().skip(1);
    let source = args.next().unwrap_or_default();
    #[cfg(all(feature = "checks", unix))]
    if matches!(source.as_str(), "--enable-daemon" | "--restore-daemon") {
        return sdk_checks::daemon(&plugins, source == "--enable-daemon");
    }
    #[cfg(feature = "checks")]
    if source == "--verify-remote" {
        return remote_checks::run(&plugins);
    }
    #[cfg(feature = "checks")]
    if source == "--verify-ui" {
        return browser::desktop_checks::run(&plugins);
    }
    #[cfg(feature = "checks")]
    if source == "--verify-fixture" {
        return sdk_checks::run(
            &plugins,
            &std::path::PathBuf::from(args.next().ok_or("Expected fixture directory")?),
        );
    }
    if source == "--smoke" {
        return smoke(&plugins, &args.next().ok_or("Expected a file path or URL after --smoke")?);
    }

    let browse =
        source.is_empty() || matches!(source.as_str(), "--library" | "--indexer" | "--remote");
    let remote = if source == "--remote" {
        Some(args.next().ok_or("Expected a remote host")?)
    } else {
        None
    };
    let initial_search = if browse {
        args.next()
    } else {
        None
    };

    let options = eframe::NativeOptions {
        viewport: (if browse {
            egui::ViewportBuilder::default()
                .with_transparent(true)
                .with_inner_size(browser_window_size())
                .with_min_inner_size([800.0, 490.0])
        } else {
            egui::ViewportBuilder::default().with_inner_size([560.0, 300.0])
        })
        .with_icon(app_icon::window_icon()),
        ..Default::default()
    };
    eframe::run_native(
        "musikcube",
        options,
        Box::new(move |cc| {
            #[cfg(target_os = "macos")]
            disable_window_animation(cc);
            cc.egui_ctx.set_zoom_factor(0.9);
            if browse {
                #[cfg(target_os = "linux")]
                let blurred = false;
                #[cfg(target_os = "linux")]
                if let Some(window) = cc.winit_window() {
                    window.set_transparent(false);
                }
                #[cfg(not(target_os = "linux"))]
                let blurred = true;
                #[cfg(not(target_os = "linux"))]
                if let Some(window) = cc.winit_window() {
                    #[cfg(windows)]
                    {
                        use winit::platform::windows::{BackdropType, WindowExtWindows};
                        // On Windows set_blur is a no-op. Ask DWM for the same acrylic as WTL.
                        window.set_system_backdrop(BackdropType::TransientWindow);
                    }
                    #[cfg(not(windows))]
                    window.set_blur(true);
                }
                let app = browser::Browser::new(
                    &cc.egui_ctx,
                    &plugins,
                    match source.as_str() {
                        "--indexer" => browser::Screen::Indexer,

                        _ => browser::Screen::Library,
                    },
                    remote.as_deref(),
                    initial_search.as_deref(),
                    blurred,
                )?;
                #[cfg(target_os = "linux")]
                let app = {
                    let mut app = app;
                    app.backdrop = backdrop::Backdrop::detect(cc);
                    app
                };
                Ok(Box::new(app))
            } else {
                Ok(Box::new(PlayerWindow::new(&cc.egui_ctx, &plugins, source)?))
            }
        }),
    )
    .map_err(|error| error.to_string())
}

#[cfg(test)]
#[path = "../tests/unit/model.rs"]
mod model_tests;

#[cfg(feature = "checks")]
#[path = "../tests/integration/sdk.rs"]
mod sdk_checks;

#[cfg(feature = "ui-tests")]
#[path = "../tests/ui/capture.rs"]
mod capture;

#[cfg(feature = "checks")]
#[path = "../tests/integration/remote.rs"]
mod remote_checks;

#[cfg(feature = "checks")]
#[path = "../tests/integration/loopback.rs"]
mod loopback_checks;

/* capture builds can exercise minimum-size layouts without changing normal defaults. */
fn browser_window_size() -> [f32; 2] {
    #[cfg(feature = "ui-tests")]
    if std::env::var("MUSIKCUBE_CAPTURE_SIZE").as_deref() == Ok("minimum") {
        return [800.0, 490.0];
    }
    [1222.0, 780.0]
}

#[cfg(test)]
#[path = "../tests/ui/zoom.rs"]
mod zoom_tests;

/* keep egui out of the reusable bindings; only its wakeup signal crosses over. */
fn ui_wake(context: &egui::Context) -> Wake {
    let context = context.clone();
    Wake::Callback(Box::new(move || context.request_repaint()))
}

#[cfg(test)]
#[path = "../tests/unit/widgets.rs"]
mod widget_tests;
