use super::*;
use crate::libraries::{LOCAL, next_id};
use ::musikcore::{IndexerState, SavedLocalLibrary};
use egui::{TextEdit, Ui};
use std::{
    collections::{HashMap, HashSet},
    path::{Path, PathBuf},
    sync::mpsc,
};

#[derive(Clone, Copy)]
enum Folder {
    Music,
    Library,
}

#[derive(PartialEq, Eq)]
enum Page {
    Edit,
    Remove,
    Confirm,
}

pub struct Manager {
    draft: LibrarySettings,
    next: u64,
    id: u64,
    original_name: String,
    focus_name: bool,
    saved_paths: Result<Vec<String>>,
    edits: HashMap<u64, Vec<String>>,
    imports: HashSet<u64>,
    selected_path: Option<usize>,
    #[cfg(feature = "checks")]
    pub(crate) next_folder: Option<Option<PathBuf>>,
    picker: Option<(Folder, mpsc::Receiver<Option<PathBuf>>)>,
    page: Page,
    error: Option<String>,
}

impl Manager {
    pub fn new(library: &mut Library, selected: Option<u64>) -> Self {
        let draft = library.settings().clone();
        let mut editor = Self {
            next: next_id(&draft),
            draft,
            id: LOCAL,
            original_name: String::new(),
            focus_name: false,
            saved_paths: Ok(Vec::new()),
            edits: HashMap::new(),
            imports: HashSet::new(),
            selected_path: None,
            #[cfg(feature = "checks")]
            next_folder: None,
            picker: None,
            page: Page::Edit,
            error: None,
        };
        if let Some(id) = selected {
            let active = editor.draft.local(id).map_or(LOCAL, |local| local.id);
            editor.select(library, active);
        } else {
            editor.add(library, String::new());
        }
        editor
    }

    fn select(&mut self, library: &mut Library, id: u64) {
        if self.id != id {
            self.finish_name();
        }
        self.id = id;
        self.original_name = self.draft.title(id).to_owned();
        self.error = None;
        self.selected_path = None;
        self.saved_paths = if id == LOCAL && library.daemon_mode() {
            Err("The local daemon manages these directories.".into())
        } else if id == LOCAL || library.settings().local(id).is_some() {
            library.local_paths(id)
        } else if self.imports.contains(&id) {
            Err("Apply to open this library in place and load its music directories.".into())
        } else {
            Ok(Vec::new())
        };
    }

    fn add(&mut self, library: &mut Library, directory: String) {
        let id = self.next;
        self.next += 1;
        let name =
            Path::new(&directory).file_name().unwrap_or_default().to_string_lossy().into_owned();
        if !directory.is_empty() {
            self.imports.insert(id);
        }
        self.draft.locals.push(SavedLocalLibrary {
            id,
            name,
            directory,
            options: Default::default(),
        });
        self.draft.set_open(id, true);
        self.select(library, id);
        self.focus_name = true;
    }

    pub(crate) fn picking(&self) -> bool {
        self.picker.is_some()
    }

    fn browse(&mut self, ctx: &egui::Context, folder: Folder) {
        let title = match folder {
            Folder::Music => "Add music directory",
            Folder::Library => "Open library directory containing musik.db",
        };
        self.error = None;
        let (tx, rx) = mpsc::channel();
        self.picker = Some((folder, rx));
        let ctx = ctx.clone();
        let pick = move || rfd::FileDialog::new().set_title(title).pick_folder();
        #[cfg(feature = "checks")]
        let pick = {
            let result = self.next_folder.take();
            move || result.unwrap_or_else(pick)
        };
        std::thread::spawn(move || {
            let _ = tx.send(pick());
            ctx.request_repaint();
        });
    }

    fn picked(&mut self, library: &mut Library, folder: Folder, path: PathBuf) -> Result<()> {
        let directory = path.to_str().ok_or("The directory name is not valid UTF-8.")?;
        match folder {
            Folder::Library => {
                if !path.join("musik.db").is_file() {
                    return Err("Choose a directory containing musik.db.".into());
                }
                self.add(library, directory.to_owned());
            }
            Folder::Music => {
                let saved = self.saved_paths.as_ref().map_err(Clone::clone)?;
                let paths = self.edits.entry(self.id).or_insert_with(|| saved.clone());
                self.selected_path =
                    Some(paths.iter().position(|p| Path::new(p) == path).unwrap_or_else(|| {
                        paths.push(directory.to_owned());
                        paths.len() - 1
                    }));
            }
        }
        Ok(())
    }

    fn row(&mut self, ui: &mut Ui, library: &Library, id: u64) -> bool {
        let mut open = self.draft.tabs.contains(&id);
        let enabled =
            id != LOCAL || (!library.daemon_mode() && (!open || self.draft.tabs.len() > 1));
        let title = match self.draft.title(id) {
            _ if id == LOCAL => "Default local library",
            name if name.trim().is_empty() => "New library",
            name => name,
        };
        let response = library_row(ui, id, title, self.id == id, enabled, &mut open);
        if response.changed() {
            self.draft.set_open(id, open);
        }
        if self.id == id && self.focus_name {
            response.scroll_to_me(None);
        }
        self.id != id && (response.clicked() || response.changed())
    }

    fn discard(&mut self) {
        self.draft.locals.retain(|entry| entry.id != self.id);
        self.draft.set_open(self.id, false);
        self.edits.remove(&self.id);
        self.imports.remove(&self.id);
    }

    fn finish_name(&mut self) {
        if let Some(local) = self.draft.locals.iter_mut().find(|l| l.id == self.id) {
            if !local.name.trim().is_empty() {
                self.original_name.clone_from(&local.name);
            } else if self.original_name.is_empty() && local.directory.is_empty() {
                self.discard();
            } else {
                local.name.clone_from(&self.original_name);
            }
        }
    }

    fn name(&mut self, ui: &mut Ui, library: &mut Library) {
        ui.horizontal(|ui| {
            ui.label("Name");
            if let Some(local) = self.draft.locals.iter_mut().find(|l| l.id == self.id) {
                let input = TextEdit::singleline(&mut local.name)
                    .id_salt(("local-name", self.id))
                    .hint_text("Library name")
                    .desired_width(f32::INFINITY);
                let response = ui.add(input);
                let blank_enter = response.lost_focus()
                    && local.name.trim().is_empty()
                    && ui.input(|i| i.key_pressed(egui::Key::Enter));
                if std::mem::take(&mut self.focus_name) || blank_enter {
                    response.request_focus();
                } else if response.lost_focus() {
                    self.finish_name();
                    if self.draft.local(self.id).is_none() {
                        self.select(library, LOCAL);
                    }
                }
            } else {
                let mut name = self.draft.title(self.id);
                ui.add_enabled(false, TextEdit::singleline(&mut name).desired_width(f32::INFINITY));
            }
        });
    }

    fn list(&mut self, ui: &mut Ui, library: &mut Library) {
        ui.label(RichText::new("Open library tabs").font(bold(14.)));
        /* switching rows can discard the unfinished one. finish drawing the list first. */
        let mut selected = None;
        list_panel(ui, "local-list", 220., |ui| {
            for row in 0..=self.draft.locals.len() {
                let id = if row == 0 {
                    LOCAL
                } else {
                    self.draft.locals[row - 1].id
                };
                if self.row(ui, library, id) {
                    selected = Some(id);
                }
            }
        });
        if let Some(id) = selected {
            self.select(library, id);
        }
        ui.horizontal_wrapped(|ui| {
            if ui.button("New").clicked() {
                self.add(library, String::new());
            }
            if ui.button("Open…").clicked() {
                self.browse(ui.ctx(), Folder::Library);
            }
            let removable = self.id != LOCAL && !self.draft.title(self.id).trim().is_empty();
            if ui.add_enabled(removable, egui::Button::new("Remove…")).clicked() {
                self.page = Page::Remove;
            }
        });
    }

    fn directories(&mut self, ui: &mut Ui, library: &mut Library) {
        ui.label(RichText::new("Music directories").font(bold(14.)));
        let saved = match &self.saved_paths {
            Ok(paths) => paths,
            Err(reason) => {
                ui.label(reason);
                return;
            }
        };
        let paths = self.edits.get(&self.id).unwrap_or(saved);
        list_panel(ui, "music-paths", 124., |ui| {
            if paths.is_empty() {
                ui.colored_label(palette(ui.ctx()).muted, "No music directories added.");
            }
            for (i, path) in paths.iter().enumerate() {
                if list_row(ui, path, self.selected_path == Some(i)).clicked() {
                    self.selected_path = Some(i);
                }
            }
        });
        let add = ui
            .horizontal_wrapped(|ui| {
                let add = ui.button("Add…").clicked();
                if ui
                    .add_enabled(
                        self.selected_path.is_some(),
                        egui::Button::new("Remove directory"),
                    )
                    .clicked()
                    && let Some(index) = self.selected_path.take()
                {
                    self.edits.entry(self.id).or_insert_with(|| saved.clone()).remove(index);
                }
                if self.edits.get(&self.id) == Some(saved) {
                    self.edits.remove(&self.id);
                }
                let state = library.local_state(self.id);
                let scanning = state == Some(IndexerState::Indexing);
                let ready = state == Some(IndexerState::Idle) && !self.edits.contains_key(&self.id);
                let label = match state {
                    Some(IndexerState::Indexing) => "Stop scan",
                    Some(IndexerState::Stopping) => "Stopping…",
                    _ => "Scan now",
                };
                if ui.add_enabled(scanning || ready, egui::Button::new(label)).clicked() {
                    self.error = if scanning {
                        library.cancel_local_scan(self.id)
                    } else {
                        library.scan_local(self.id)
                    }
                    .err();
                }
                add
            })
            .inner;
        if add {
            self.browse(ui.ctx(), Folder::Music);
        }
    }

    pub fn show(&mut self, ui: &mut Ui, library: &mut Library) {
        if let Some((folder, rx)) = self.picker.take() {
            match rx.try_recv() {
                Ok(Some(path)) => self.error = self.picked(library, folder, path).err(),
                Ok(None) => (),
                Err(mpsc::TryRecvError::Empty) => self.picker = Some((folder, rx)),
                Err(mpsc::TryRecvError::Disconnected) => {
                    self.error = Some("Could not open the folder picker.".into())
                }
            }
        }
        ui.add_enabled_ui(!self.picking(), |ui| match self.page {
            Page::Edit => {
                ui.spacing_mut().item_spacing = vec2(8., 7.);
                ui.horizontal_top(|ui| {
                    let gap = 16.;
                    let width = (ui.available_width() - gap) / 3.;
                    ui.vertical(|ui| {
                        ui.set_width(width);
                        self.list(ui, library);
                    });
                    ui.add_space(gap - ui.spacing().item_spacing.x);
                    ui.vertical(|ui| {
                        self.name(ui, library);
                        self.directories(ui, library);
                        let options = self.draft.locals.iter_mut().find(|l| l.id == self.id)
                            .map_or(&mut self.draft.default_local, |entry| &mut entry.options);
                        ui.spacing_mut().interact_size.y = 22.;
                        ui.checkbox(&mut options.scan_on_startup, "Scan on startup");
                        ui.checkbox(&mut options.remove_missing_files, "Remove missing files from the library");
                    });
                });
            }
            Page::Remove => {
                ui.label(RichText::new(format!("Remove “{}”?", self.draft.title(self.id))).font(bold(14.)));
                ui.label("Apply to forget this library. The database and music files will stay on disk.");
            }
            Page::Confirm => {
                ui.label(RichText::new("Open in place?").font(bold(14.)));
                ui.label("musikcube may permanently upgrade the database. Older versions may no longer open it. Back up your data before continuing.");
                for local in self.pending(library) {
                    ui.label(Path::new(&local.directory).join("musik.db").display().to_string());
                }
            }
        });
        if let Some(message) = &self.error {
            ui.colored_label(palette(ui.ctx()).red, message);
        }
    }

    fn pending(&self, library: &Library) -> impl Iterator<Item = &SavedLocalLibrary> {
        self.draft.locals.iter().filter(|entry| {
            self.imports.contains(&entry.id) && library.settings().local(entry.id).is_none()
        })
    }

    pub fn cancel(&mut self) -> bool {
        if self.picking() {
            return false;
        }
        if self.page == Page::Edit {
            return true;
        }
        self.error = None;
        self.page = Page::Edit;
        false
    }

    pub fn footer(&mut self, ui: &mut Ui, library: &mut Library) -> bool {
        let label = match self.page {
            Page::Edit => "Apply",
            Page::Confirm => "Open in Place",
            Page::Remove => "Remove",
        };
        let w = ((ui.available_width() - 8.) / 2.).min(118.);
        ui.add_space((ui.available_width() - 2. * w - 8.).max(0.));
        let submit = action(ui, label, true, !self.picking(), w);
        if action(ui, "Cancel", false, !self.picking(), w) {
            return self.cancel();
        }
        if !submit {
            return false;
        }
        self.error = None;
        match self.page {
            Page::Remove => {
                self.discard();
                self.select(library, LOCAL);
                self.page = Page::Edit;
            }
            Page::Edit if self.pending(library).next().is_some() => self.page = Page::Confirm,
            Page::Edit | Page::Confirm => {
                self.page = Page::Edit;
                let settings = &mut self.draft;
                for local in &mut settings.locals {
                    local.name = local.name.trim().to_owned();
                }
                if settings.tabs.contains(&library.settings().selected) {
                    settings.selected = library.settings().selected;
                }
                if let Err(error) = library.apply_local_settings(settings, &mut self.edits) {
                    self.select(library, self.id);
                    self.error = Some(error);
                    return false;
                }
                return true;
            }
        }
        false
    }
}

fn list_row(ui: &mut Ui, title: &str, selected: bool) -> egui::Response {
    let button = egui::Button::new("").left_text(title).selected(selected).truncate();
    ui.add_sized([ui.available_width(), 26.], button).on_hover_text(title)
}
