use super::*;
use crate::libraries::{LOCAL, next_id};
use ::musikcore::{IndexerState, SavedLocalLibrary};
use egui::{TextEdit, Ui};
use std::{
    collections::{HashMap, HashSet},
    path::Path,
    sync::mpsc,
};

type DirectoryPicker = mpsc::Receiver<Result<Option<String>>>;

#[derive(PartialEq, Eq)]
enum Page {
    Edit,
    Open,
    Remove,
    Confirm,
}

pub struct Manager {
    draft: LibrarySettings,
    next: u64,
    id: u64,
    focus_name: bool,
    saved_paths: Result<Vec<String>>,
    edits: HashMap<u64, Vec<String>>,
    imports: HashSet<u64>,
    selected_path: Option<usize>,
    input: String,
    picker: Option<DirectoryPicker>,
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
            focus_name: false,
            saved_paths: Ok(Vec::new()),
            edits: HashMap::new(),
            imports: HashSet::new(),
            selected_path: None,
            input: String::new(),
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
        self.id = id;
        self.input.clear();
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

    fn row(&mut self, ui: &mut Ui, library: &mut Library, row: usize, id: u64) {
        let mut open = self.draft.tabs.contains(&id);
        let enabled =
            id != LOCAL || (!library.daemon_mode() && (!open || self.draft.tabs.len() > 1));
        let toggle = ui
            .add_enabled(enabled, egui::Checkbox::without_text(&mut open))
            .on_hover_text(format!("Show the {} tab", self.draft.title(id)));
        if toggle.changed() {
            self.draft.set_open(id, open);
        }
        if self.id == id && id != LOCAL {
            let input = TextEdit::singleline(&mut self.draft.locals[row - 1].name)
                .hint_text("Library name")
                .desired_width(f32::INFINITY);
            let response = ui.add(input);
            if std::mem::take(&mut self.focus_name) {
                response.request_focus();
                response.scroll_to_me(None);
            }
        } else {
            let title = if id == LOCAL {
                "Default local library"
            } else {
                self.draft.title(id)
            };
            let response = list_row(ui, title, id == self.id);
            if id != self.id && (toggle.changed() || response.clicked()) {
                self.select(library, id);
                self.focus_name = id != LOCAL;
            }
        }
    }

    fn list(&mut self, ui: &mut Ui, library: &mut Library) {
        ui.strong("Open library tabs");
        egui::ScrollArea::vertical()
            .id_salt("local-list")
            .max_height(175.)
            .auto_shrink([false, false])
            .show(ui, |ui| {
                for row in 0..=self.draft.locals.len() {
                    let id = if row == 0 {
                        LOCAL
                    } else {
                        self.draft.locals[row - 1].id
                    };
                    ui.push_id(id, |ui| ui.horizontal(|ui| self.row(ui, library, row, id)));
                }
            });
        ui.horizontal_wrapped(|ui| {
            if ui.button("New").clicked() {
                self.add(library, String::new());
            }
            if ui.button("Open…").clicked() {
                self.input.clear();
                self.error = None;
                self.page = Page::Open;
            }
            if ui.add_enabled(self.id != LOCAL, egui::Button::new("Remove…")).clicked() {
                self.page = Page::Remove;
            }
        });
    }

    fn directories(&mut self, ui: &mut Ui, library: &mut Library) {
        ui.strong("Music directories");
        let saved = match &self.saved_paths {
            Ok(paths) => paths,
            Err(reason) => {
                ui.label(reason);
                return;
            }
        };
        let paths = self.edits.get(&self.id).unwrap_or(saved);
        egui::ScrollArea::vertical()
            .id_salt("music-paths")
            .max_height(145.)
            .auto_shrink([false, false])
            .show(ui, |ui| {
                for (i, path) in paths.iter().enumerate() {
                    if list_row(ui, path, self.selected_path == Some(i)).clicked() {
                        self.selected_path = Some(i);
                    }
                }
            });
        directory_input(ui, &mut self.input, &mut self.picker, "Absolute directory path");
        ui.horizontal_wrapped(|ui| {
            if ui.add_enabled(!self.input.is_empty(), egui::Button::new("Add")).clicked() {
                if !Path::new(&self.input).is_absolute() {
                    self.error = Some("Enter an absolute directory path.".into());
                } else {
                    let paths = self.edits.entry(self.id).or_insert_with(|| saved.clone());
                    let path = std::mem::take(&mut self.input);
                    if !paths.iter().any(|saved| Path::new(saved) == Path::new(&path)) {
                        paths.push(path);
                    }
                    self.error = None;
                }
            }
            if ui
                .add_enabled(self.selected_path.is_some(), egui::Button::new("Remove directory"))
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
        });
    }

    pub fn show(&mut self, ui: &mut Ui, library: &mut Library) {
        if let Some(rx) = &self.picker
            && let Ok(result) = rx.try_recv()
        {
            self.picker = None;
            match result {
                Ok(Some(path)) => self.input = path,
                Ok(None) => (),
                Err(message) => self.error = Some(message),
            }
        }
        ui.add_enabled_ui(self.picker.is_none(), |ui| match self.page {
            Page::Edit => {
                ui.columns_const(|[left, right]| {
                    self.list(left, library);
                    self.directories(right, library);
                });
                let options = self.draft.locals.iter_mut().find(|l| l.id == self.id)
                    .map_or(&mut self.draft.default_local, |entry| &mut entry.options);
                ui.horizontal_wrapped(|ui| {
                    ui.checkbox(&mut options.scan_on_startup, "Scan on startup");
                    ui.checkbox(&mut options.remove_missing_files, "Remove missing files from the library");
                });
            }
            Page::Open => {
                ui.label("Choose the library directory containing musik.db.");
                directory_input(ui, &mut self.input, &mut self.picker, "Library directory");
            }
            Page::Remove => {
                ui.strong(format!("Remove “{}”?", self.draft.title(self.id)));
                ui.label("Apply to forget this library. The database and music files will stay on disk.");
            }
            Page::Confirm => {
                ui.strong("Open in place?");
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
        if self.page == Page::Edit {
            return true;
        }
        self.error = None;
        self.input.clear();
        self.picker = None;
        self.page = Page::Edit;
        false
    }

    pub fn footer(&mut self, ui: &mut Ui, library: &mut Library) -> bool {
        let label = match self.page {
            Page::Edit => "Apply",
            Page::Open => "Open",
            Page::Confirm => "Open in Place",
            Page::Remove => "Remove",
        };
        let w = ((ui.available_width() - 8.) / 2.).min(118.);
        ui.add_space((ui.available_width() - 2. * w - 8.).max(0.));
        let submit = action(ui, label, true, self.picker.is_none(), w);
        if action(ui, "Cancel", false, true, w) {
            return self.cancel();
        }
        if !submit {
            return false;
        }
        self.error = None;
        match self.page {
            Page::Open => {
                let path = Path::new(&self.input);
                if !path.is_absolute() || !path.join("musik.db").is_file() {
                    self.error = Some("Choose an absolute directory containing musik.db.".into());
                    return false;
                }
                let directory = std::mem::take(&mut self.input);
                self.add(library, directory);
                self.page = Page::Edit;
            }
            Page::Remove => {
                self.draft.locals.retain(|entry| entry.id != self.id);
                self.draft.set_open(self.id, false);
                self.edits.remove(&self.id);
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

fn directory_input(
    ui: &mut Ui,
    input: &mut String,
    picker: &mut Option<DirectoryPicker>,
    hint: &'static str,
) {
    ui.horizontal(|ui| {
        #[cfg(any(target_os = "macos", windows))]
        if ui.button("Browse…").clicked() {
            let (tx, rx) = mpsc::channel();
            *picker = Some(rx);
            let ctx = ui.ctx().clone();
            std::thread::spawn(move || {
                let _ = tx.send(choose_directory(hint));
                ctx.request_repaint();
            });
        }
        #[cfg(not(any(target_os = "macos", windows)))]
        let _ = picker;
        ui.add(TextEdit::singleline(input).desired_width(f32::INFINITY).hint_text(hint));
    });
}

#[cfg(windows)]
fn choose_directory(title: &str) -> Result<Option<String>> {
    Ok(rfd::FileDialog::new()
        .set_title(title)
        .pick_folder()
        .map(|p| p.to_string_lossy().into_owned()))
}

#[cfg(target_os = "macos")]
fn choose_directory(title: &str) -> Result<Option<String>> {
    let script = format!(r#"POSIX path of (choose folder with prompt "{title}")"#);
    let out = std::process::Command::new("/usr/bin/osascript")
        .args(["-e", &script])
        .output()
        .map_err(|e| e.to_string())?;
    if out.status.success() {
        Ok(Some(String::from_utf8_lossy(&out.stdout).trim_end().to_owned()))
    } else if String::from_utf8_lossy(&out.stderr).contains("-128") {
        Ok(None)
    } else {
        Err(String::from_utf8_lossy(&out.stderr).into_owned())
    }
}
