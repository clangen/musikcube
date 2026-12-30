/* application setup chooses either a library runtime or a standalone URI
player. ownership, dispatch, and native callbacks stay in the binding crate;
this adapter converts errors to text for presentation. */
pub use ::musikcore::{PlayerSnapshot as Snapshot, Wake};
use std::{cell::RefCell, path::Path};
pub type Result<T> = std::result::Result<T, String>;

pub struct Runtime {
    player: RefCell<Option<::musikcore::Player>>,
    core: ::musikcore::Context,
}
impl Runtime {
    pub fn new(plugins: &Path, wake: Wake) -> Result<Self> {
        let core = ::musikcore::Context::builder()
            .services(::musikcore::Services::PLUGINS)
            .plugin_directory(plugins)
            .wake(wake)
            .build()
            .map_err(|e| e.to_string())?;
        let player = ::musikcore::Player::new(&core).map_err(|e| e.to_string())?;
        Ok(Self {
            player: RefCell::new(Some(player)),
            core,
        })
    }
    pub fn library(plugins: &Path, wake: Wake) -> Result<Self> {
        let open = || {
            ::musikcore::Context::builder()
                .start_local(true)
                .logging(true)
                .plugin_directory(plugins)
                .wake(wake)
                .build()
                .map_err(|e| e.to_string())
        };
        #[cfg(unix)]
        let core = crate::daemon::without_local_session(open)?;
        #[cfg(not(unix))]
        let core = open()?;
        Ok(Self {
            player: RefCell::new(None),
            core,
        })
    }
    pub fn core(&self) -> &::musikcore::Context {
        &self.core
    }
    pub fn dispatch(&self) -> Result<()> {
        self.core.dispatch().map_err(|e| e.to_string())
    }
    pub fn notification(&self) -> Option<Snapshot> {
        self.player.borrow().as_ref().and_then(|p| p.take_notification())
    }
    pub fn snapshot(&self) -> Result<Snapshot> {
        self.player.borrow().as_ref().ok_or("No URI player")?.snapshot().map_err(|e| e.to_string())
    }
    pub fn play(&self, uri: &str) -> Result<()> {
        self.player
            .borrow_mut()
            .as_mut()
            .ok_or("No URI player")?
            .play(uri)
            .map_err(|e| e.to_string())
    }
    pub fn pause(&self) -> Result<()> {
        self.player.borrow_mut().as_mut().ok_or("No URI player")?.pause().map_err(|e| e.to_string())
    }
    pub fn resume(&self) -> Result<()> {
        self.player
            .borrow_mut()
            .as_mut()
            .ok_or("No URI player")?
            .resume()
            .map_err(|e| e.to_string())
    }
    pub fn stop(&self) -> Result<()> {
        self.player.borrow_mut().as_mut().ok_or("No URI player")?.stop().map_err(|e| e.to_string())
    }
    pub fn seek(&self, seconds: f64) -> Result<()> {
        let position =
            std::time::Duration::try_from_secs_f64(seconds).map_err(|e| e.to_string())?;
        self.player
            .borrow_mut()
            .as_mut()
            .ok_or("No URI player")?
            .seek(position)
            .map_err(|e| e.to_string())
    }
    pub fn close(&mut self) -> Result<()> {
        #[cfg(unix)]
        if self.player.get_mut().is_none() {
            return crate::daemon::without_local_session(|| {
                self.core.close().map_err(|e| e.to_string())
            });
        }
        self.player.get_mut().take();
        self.core.close().map_err(|e| e.to_string())
    }
}
