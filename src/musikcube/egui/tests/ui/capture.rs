/* warm real asynchronous data and capture only after modal/hover transitions
settle. unlike the old two-frame hook, the viewport closes through normal teardown.
this helper is absent from normal builds. */
use crate::{library::Library, musikcore::Result};
use eframe::egui;
use std::{
    path::PathBuf,
    time::{Duration, Instant},
};
/* settle the initial viewport before opening the capture window. */
pub fn prepare(c: &mut Library, ctx: &egui::Context) -> Result<()> {
    if std::env::var_os("MUSIKCUBE_CAPTURE_TO").is_none() {
        return Ok(());
    }
    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline {
        c.dispatch(ctx)?;
        if !c.browse.searching && !c.categories_loading() {
            c.viewport(0..c.count().min(40), ctx);
            if c.count() == 0 || c.row(0).is_some() {
                return Ok(());
            }
        }
        std::thread::park_timeout(Duration::from_millis(5));
    }
    Err("Timed out preparing screenshot data.".into())
}
pub struct Capture {
    path: Option<PathBuf>,
    started: Option<Instant>,
    requested: bool,
}
impl Capture {
    /* no destination means a normal interactive run with no capture behavior. */
    pub fn new() -> Self {
        Self {
            path: std::env::var_os("MUSIKCUBE_CAPTURE_TO").map(PathBuf::from),
            started: None,
            requested: false,
        }
    }
    /* wait for visible transitions, save one rendered frame, then close normally. */
    pub fn tick(&mut self, ctx: &egui::Context) {
        let Some(path) = &self.path else {
            return;
        };
        if self.requested {
            return;
        }
        let started = *self.started.get_or_insert_with(Instant::now);
        if started.elapsed() < Duration::from_millis(350) {
            ctx.request_repaint_after(Duration::from_millis(16));
            return;
        }
        self.requested = true;
        let path = path.clone();
        let ui = ctx.clone();
        ctx.request_screenshot(move |image| {
            let rgba: Vec<_> = image.pixels.iter().flat_map(|pixel| pixel.to_array()).collect();
            if let Err(error) = image::save_buffer(
                &path,
                &rgba,
                image.size[0] as u32,
                image.size[1] as u32,
                image::ColorType::Rgba8,
            ) {
                eprintln!("Capture failed: {error}");
            }
            ui.send_viewport_cmd(egui::ViewportCommand::Close);
        });
    }
}
