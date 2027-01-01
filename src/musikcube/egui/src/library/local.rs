use super::*;
use ::musikcore::{
    Context, Indexer, IndexerState, LibraryAccess, LibrarySettings, PathKind, SavedLocalLibrary,
};

pub(super) struct Local {
    pub(super) view: ::musikcore::Library,
    pub(super) indexer: Indexer,
    pub(super) scan_updates: Option<i32>,
}

impl Local {
    pub(super) fn new(core: &Context, view: ::musikcore::Library) -> Result<Self> {
        let indexer = view.indexer(core).map_err(|e| e.to_string())?;
        // A migration scan can already be running when we subscribe.
        let scan_updates =
            matches!(indexer.state(), Ok(IndexerState::Indexing | IndexerState::Stopping))
                .then_some(0);
        Ok(Self {
            view,
            indexer,
            scan_updates,
        })
    }

    fn open(core: &Context, saved: &SavedLocalLibrary, access: LibraryAccess) -> Result<Self> {
        let view = ::musikcore::Library::open_local(core, saved.directory.as_ref(), access)
            .map_err(|e| format!("{}: {e}", saved.directory))?;
        Self::new(core, view)
    }
}

impl Library {
    pub(super) fn local_id(&self, view: &::musikcore::Library) -> Option<u64> {
        self.locals
            .iter()
            .find_map(|(&id, local)| local.as_ref().ok()?.view.same_library(view).then_some(id))
    }

    pub(super) fn local_key(&self, id: u64) -> String {
        if let Some(local) = self.settings().local(id) {
            format!("local:{}", local.directory)
        } else {
            format!(
                "local:{}",
                std::env::var("XDG_CONFIG_HOME").unwrap_or_else(|_| "default".into())
            )
        }
    }

    pub(super) fn open_local(&mut self, saved: &SavedLocalLibrary) {
        if matches!(self.locals.get(&saved.id), Some(Ok(_))) {
            return;
        }
        let result =
            Local::open(self.core(), saved, LibraryAccess::ReadWriteExisting).and_then(|local| {
                if self.local_id(&local.view).is_some() {
                    return Err("This database is already open in another library.".into());
                }
                Ok(local)
            });
        self.locals.insert(saved.id, result);
    }

    fn indexer(&mut self, id: u64) -> Result<&mut Indexer> {
        if id == LOCAL && self.daemon_mode() {
            return Err("The daemon manages this library.".into());
        }
        if !self.locals.contains_key(&id) {
            let saved = self.settings().local(id).ok_or("Unknown local library.")?.clone();
            self.open_local(&saved);
        }
        self.locals
            .get_mut(&id)
            .unwrap()
            .as_mut()
            .map(|local| &mut local.indexer)
            .map_err(|e| e.clone())
    }

    pub fn local_paths(&mut self, id: u64) -> Result<Vec<String>> {
        self.indexer(id)?.paths().map_err(|e| e.to_string())
    }

    pub fn local_state(&self, id: u64) -> Option<IndexerState> {
        if id == LOCAL && self.daemon_mode() {
            return None;
        }
        self.locals.get(&id)?.as_ref().ok()?.indexer.state().ok()
    }

    pub fn scan_updates(&self, id: u64) -> Option<i32> {
        if id == LOCAL && self.daemon_mode() {
            return None;
        }
        self.locals.get(&id)?.as_ref().ok()?.scan_updates
    }

    pub fn scan_local(&mut self, id: u64) -> Result<()> {
        self.indexer(id)?.schedule(::musikcore::Scan::All).map_err(|e| e.to_string())
    }

    pub fn cancel_local_scan(&mut self, id: u64) -> Result<()> {
        self.indexer(id)?.cancel().map_err(|e| e.to_string())
    }

    pub(super) fn scan_on_startup(&mut self) {
        for id in self.settings().tabs.clone() {
            let enabled = if id == LOCAL {
                !self.daemon_mode() && self.settings().default_local.scan_on_startup
            } else {
                self.settings().local(id).is_some_and(|local| local.options.scan_on_startup)
            };
            if enabled && self.ready(id) {
                let result = self.scan_local(id);
                self.action(result);
            }
        }
    }

    pub fn apply_local_settings(
        &mut self,
        draft: &mut LibrarySettings,
        paths: &mut HashMap<u64, Vec<String>>,
    ) -> Result<()> {
        let mut settings = draft.clone();
        if self.daemon_mode() && !settings.tabs.contains(&LOCAL) {
            return Err("Keep the default library open while using the local daemon.".into());
        }
        let mut created = HashSet::new();
        for local in &mut settings.locals {
            if let Some(saved) = self.settings().local(local.id) {
                /* a retry after a failed path edit must keep the database we already saved. */
                local.directory.clone_from(&saved.directory);
            } else if local.directory.is_empty() {
                let data = self.core().path(PathKind::Data).map_err(|e| e.to_string())?;
                let stamp = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map_err(|e| e.to_string())?
                    .as_nanos();
                let directory = data.join("libraries").join(format!("{}-{stamp}", local.id));
                local.directory = directory
                    .into_os_string()
                    .into_string()
                    .map_err(|_| "Invalid library path.")?;
                created.insert(local.id);
            }
        }
        settings.validate().map_err(|e| e.to_string())?;

        /* verify new entries before saving. two directory names can refer to one database. */
        let mut opened: HashMap<u64, Local> = HashMap::new();
        for saved in &settings.locals {
            if self.settings().local(saved.id).is_some() || created.contains(&saved.id) {
                continue;
            }
            let local = Local::open(self.core(), saved, LibraryAccess::ReadWriteExisting)?;
            if self.local_id(&local.view).is_some()
                || opened.values().any(|other| other.view.same_library(&local.view))
            {
                return Err("This database already belongs to another library.".into());
            }
            opened.insert(saved.id, local);
        }
        /* check imports before creating anything. keep each new database in
        the draft so a later failure can be retried without creating another. */
        for (entry, saved) in draft.locals.iter_mut().zip(&settings.locals) {
            if !created.contains(&saved.id) {
                continue;
            }
            let directory = std::path::Path::new(&saved.directory);
            std::fs::create_dir_all(directory.parent().expect("generated library directory"))
                .map_err(|e| e.to_string())?;
            std::fs::create_dir(directory).map_err(|e| e.to_string())?;
            let local = Local::open(self.core(), saved, LibraryAccess::ReadWrite)?;
            entry.directory.clone_from(&saved.directory);
            opened.insert(saved.id, local);
        }
        for &id in paths.keys() {
            if !opened.contains_key(&id) {
                self.indexer(id)?;
            }
        }
        /* a path change starts a scan. publish its cleanup preference first. */
        self.persist(&settings)?;
        self.locals.extend(opened.into_iter().map(|(id, local)| (id, Ok(local))));
        self.activate_settings(settings, false)
            .map_err(|e| format!("Library settings saved. Could not apply tabs. {e}"))?;
        for id in std::iter::once(LOCAL).chain(draft.locals.iter().map(|local| local.id)) {
            let Some(roots) = paths.get(&id) else {
                continue;
            };
            if let Err(error) = self.indexer(id)?.set_paths(roots) {
                let reason = if error.kind == ::musikcore::ErrorKind::StaleSnapshot {
                    paths.remove(&id);
                    "Directories changed elsewhere. Review the updated list.".to_string()
                } else {
                    error.to_string()
                };
                return Err(format!(
                    "Library settings and earlier edits saved. Could not save directories for {}. {reason}",
                    draft.title(id)
                ));
            }
        }
        Ok(())
    }
}
