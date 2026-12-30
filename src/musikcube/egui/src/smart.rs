//! Modal state is independent of the browser's track window and its search
//! generation. A count can finish without changing selection or playback.
mod rows;
mod rules;

use crate::{dialogs::action, library::Library, widgets::*};
use ::musikcore::{
    ErrorKind, Playlist, PlaylistId, PlaylistKind, Request, Sort, SourceId, predicates::*,
};
use eframe::egui::{self, RichText, Ui};
use rows::{Rows, order_name};
use rules::{Node, Rule, Schema};
use std::{
    cell::RefCell,
    rc::Rc,
    time::{Duration, Instant},
};

enum Reply {
    Definition(SmartPlaylistDefinition),
    Schema(Schema),
    Count(usize),
    Saved(PlaylistId),
}

#[derive(Clone, Copy, PartialEq)]
enum Operation {
    Load,
    Schema,
    Count,
    Save,
}

type Inbox = Rc<RefCell<Option<::musikcore::Result<Reply>>>>;

struct Pending {
    operation: Operation,
    request: Request,
    inbox: Inbox,
}

impl Drop for Pending {
    fn drop(&mut self) {
        if !self.request.is_finished() {
            let _ = self.request.cancel();
        }
    }
}

pub struct Editor {
    library_revision: u64,
    target: Option<PlaylistId>,
    copy: Option<(i64, u64)>,
    definition: Option<SmartPlaylistDefinition>,
    show_loading: Instant,
    focus_name: bool,
    name: String,
    source: Option<SourceId>,
    order: Sort,
    limited: bool,
    limit: String,
    schema: Option<Schema>,
    root: Option<Rule>,
    rows: Rows,
    query: Option<TrackPredicateQuery>,
    pending: Option<Pending>,
    count_at: Option<Instant>,
    count: Option<usize>,
    error: Option<String>,
    reload: bool,
    uncertain: bool,
}

impl Editor {
    fn blank(library: &Library) -> Self {
        Self {
            library_revision: library.source_revision(),
            target: None,
            copy: None,
            definition: None,
            show_loading: Instant::now() + Duration::from_millis(150),
            focus_name: true,
            name: String::new(),
            source: library.browse.source.clone(),
            order: Sort::Album,
            limited: false,
            limit: "50".into(),
            schema: None,
            root: None,
            rows: Rows::default(),
            query: None,
            pending: None,
            count_at: None,
            count: None,
            error: None,
            reload: false,
            uncertain: false,
        }
    }

    pub fn create(library: &Library, source: Option<SourceId>) -> Self {
        let mut editor = Self::blank(library);
        editor.source = source;
        editor.load(library);
        editor
    }

    pub fn new(library: &Library, target: Option<PlaylistId>) -> Self {
        let mut editor = Self::blank(library);
        editor.target = target;
        editor.load(library);
        editor
    }

    pub fn copy(library: &Library, entry: &Playlist) -> Self {
        let mut editor = Self::blank(library);
        editor.name = format!("{} copy", entry.name);
        editor.source = None;
        editor.copy = Some((entry.id.as_raw(), library.browse.revision));
        editor
    }

    // Every submission has its own inbox. Even a late completion after
    // cancellation can only write to the retired inbox.
    fn submit(
        &mut self,
        operation: Operation,
        start: impl FnOnce(Inbox) -> ::musikcore::Result<Request>,
    ) {
        self.pending = None;
        self.error = None;
        let inbox = Inbox::default();
        match start(inbox.clone()) {
            Ok(request) => {
                self.pending = Some(Pending {
                    operation,
                    request,
                    inbox,
                })
            }
            Err(error) => self.failed(operation, error),
        }
    }

    fn failed(&mut self, operation: Operation, error: ::musikcore::Error) {
        self.reload = operation == Operation::Load
            || (operation == Operation::Save && error.kind == ErrorKind::StaleSnapshot);
        self.uncertain = error.kind == ErrorKind::OutcomeUnknown;
        if operation == Operation::Count {
            self.query = None;
        }
        if operation == Operation::Schema {
            // Never validate edits against another source's schema after failure.
            self.schema = None;
        }
        self.error = Some(if self.uncertain {
            "Save outcome unknown. Close and check the library before retrying.".into()
        } else if self.reload && operation == Operation::Save {
            "Playlist changed elsewhere. Reload to discard this draft.".into()
        } else {
            error.to_string()
        });
    }

    fn load(&mut self, library: &Library) {
        self.reload = false;
        self.count_at = None;
        if let Some(id) = self.target.clone() {
            self.submit(Operation::Load, |inbox| {
                library.library().smart_playlist_definition(library.core(), &id, move |r| {
                    *inbox.borrow_mut() = Some(r.map(Reply::Definition))
                })
            });
        } else {
            self.refresh(library);
        }
    }

    fn refresh(&mut self, library: &Library) {
        self.count_at = None;
        self.count = None;
        self.query = None;
        // Keep the previous rows visible but disabled during a refresh. This
        // avoids collapsing and recentering the sheet on every source change.
        let source = self.source.clone();
        self.submit(Operation::Schema, |inbox| {
            library.library().track_predicate_query_schema(
                library.core(),
                source.as_ref().map_or(PredicateScope::Global, PredicateScope::Source),
                move |r| *inbox.borrow_mut() = Some(r.map(Reply::Schema)),
            )
        });
    }

    fn bind(&mut self, schema: Schema) {
        if self.root.is_none() {
            if let Some(original) = &self.definition {
                let query = &original.playlist.query;
                self.order = query.order;
                self.limited = query.max_tracks.is_some();
                self.limit = query.max_tracks.unwrap_or(50).to_string();
                self.root = Some(Rule::load(&query.predicate, &schema, &mut self.rows.next));
            } else {
                self.order = schema.orders[0];
                let child = Rule::blank(&schema, &mut self.rows.next);
                self.root = Some(Rule::new(
                    &mut self.rows.next,
                    Node::Group {
                        any: false,
                        children: vec![child],
                    },
                ));
            }
        }
        self.schema = Some(schema);
        self.validate(Duration::ZERO);
    }

    fn build(&self) -> Result<TrackPredicateQuery, rules::Validation> {
        let schema = self.schema.as_ref().unwrap();
        if !schema.orders.contains(&self.order) {
            return Err((0, "Choose a supported sort order.".into()));
        }
        let max_tracks = if self.limited {
            Some(
                self.limit
                    .trim()
                    .parse::<u32>()
                    .ok()
                    .filter(|&n| n > 0 && n <= i32::MAX as u32)
                    .ok_or_else(|| {
                        (0, "Enter a positive track limit up to 2147483647.".to_string())
                    })?,
            )
        } else {
            None
        };
        Ok(TrackPredicateQuery {
            predicate: self.root.as_ref().unwrap().build(schema)?,
            order: self.order,
            max_tracks,
        })
    }

    fn validate(&mut self, delay: Duration) {
        self.pending = None;
        self.count = None;
        self.error = None;
        self.rows.invalid = None;
        self.query = None;
        self.count_at = None;
        match self.build() {
            Ok(query) => {
                self.query = Some(query);
                self.count_at = Some(Instant::now() + delay);
            }
            Err((id, message)) => {
                self.rows.invalid = Some(id);
                self.error = Some(message);
            }
        }
    }

    fn evaluate(&mut self, ctx: &egui::Context, library: &Library) {
        let Some(at) = self.count_at else {
            return;
        };
        if at > Instant::now() {
            ctx.request_repaint_after(at.saturating_duration_since(Instant::now()));
            return;
        }
        self.count_at = None;
        let source = self.source.clone();
        let Some(query) = self.query.clone() else {
            return;
        };
        self.submit(Operation::Count, |inbox| {
            library.library().open_track_predicate_query(
                library.core(),
                source.as_ref().map_or(PredicateScope::Global, PredicateScope::Source),
                &query,
                move |r| *inbox.borrow_mut() = Some(r.map(|tracks| Reply::Count(tracks.len()))),
            )
        });
    }

    fn save(&mut self, library: &Library) {
        self.count_at = None;
        let name = self.name.trim().to_owned();
        if let Some((id, revision)) = self.copy {
            let Some(snapshot) = library.open_snapshot(id, revision) else {
                self.error = Some("The open result changed. Reopen the copy dialog.".into());
                return;
            };
            self.submit(Operation::Save, |inbox| {
                library.library().create_playlist_from_tracks(
                    library.core(),
                    &name,
                    snapshot,
                    move |r| *inbox.borrow_mut() = Some(r.map(Reply::Saved)),
                )
            });
            return;
        }
        let Some(query) = self.query.clone() else {
            return;
        };
        let playlist = SmartPlaylist {
            name,
            source: self.source.clone(),
            query,
        };
        let original = self.definition.clone();
        self.submit(Operation::Save, |inbox| {
            let done =
                move |r: ::musikcore::Result<_>| *inbox.borrow_mut() = Some(r.map(Reply::Saved));
            if let Some(mut definition) = original {
                definition.playlist = playlist;
                library.library().update_smart_playlist(library.core(), &definition, done)
            } else {
                library.library().create_smart_playlist(library.core(), &playlist, done)
            }
        });
    }

    fn poll(&mut self, library: &mut Library) -> bool {
        let Some(result) =
            self.pending.as_ref().and_then(|pending| pending.inbox.borrow_mut().take())
        else {
            return false;
        };
        let pending = self.pending.take().unwrap();
        match result {
            Err(error) => self.failed(pending.operation, error),
            Ok(Reply::Definition(definition)) => {
                self.source = definition.playlist.source.clone();
                self.name.clone_from(&definition.playlist.name);
                self.definition = Some(definition);
                self.root = None;
                self.refresh(library);
            }
            Ok(Reply::Schema(schema)) => self.bind(schema),
            Ok(Reply::Count(count)) => self.count = Some(count),
            Ok(Reply::Saved(id)) => {
                let entry = Playlist {
                    id,
                    name: self.name.trim().to_owned(),
                    source: self.source.clone(),
                    kind: if self.copy.is_some() {
                        PlaylistKind::Manual
                    } else {
                        PlaylistKind::Smart
                    },
                };
                let result = library.open_saved(entry);
                library.action(result);
                return true;
            }
        }
        false
    }

    fn fields(&mut self, ui: &mut Ui, library: &Library, height: f32) {
        let copy = self.copy.is_some();
        let width = ui.available_width();
        let mut changed = false;
        let owner = self.source.clone();
        ui.horizontal(|ui| {
            ui.add_sized([60.0, 24.0], egui::Label::new("Name"));
            let input = ui.add(
                egui::TextEdit::singleline(&mut self.name)
                    .hint_text("Playlist name")
                    .desired_width(
                        width
                            - if copy {
                                82.0
                            } else {
                                381.0
                            },
                    )
                    .select_on_tab(),
            );
            if self.focus_name && ui.is_enabled() {
                input.request_focus();
                self.focus_name = false;
            }
            if !copy {
                ui.add_sized([68.0, 24.0], egui::Label::new("Source"));
                let label = match &self.source {
                    None => "All sources",
                    Some(id) => library
                        .browse
                        .sources
                        .iter()
                        .find(|s| &s.id == id)
                        .map_or("Unavailable source", |s| s.label.as_str()),
                };
                egui::ComboBox::from_id_salt("owner")
                    .selected_text(label)
                    .width(214.0)
                    .truncate()
                    .show_ui(ui, |ui| {
                        ui.selectable_value(&mut self.source, None, "All sources");
                        for entry in &library.browse.sources {
                            ui.selectable_value(
                                &mut self.source,
                                Some(entry.id.clone()),
                                &entry.label,
                            );
                        }
                    });
            }
        });
        if copy {
            return;
        }
        if owner != self.source {
            self.refresh(library);
            ui.disable();
        }
        let (Some(schema), Some(root)) = (&self.schema, &mut self.root) else {
            return;
        };
        ui.horizontal(|ui| {
            ui.add_sized([60.0, 24.0], egui::Label::new("Order by"));
            egui::ComboBox::from_id_salt("sort")
                .width(width - 382.0)
                .selected_text(order_name(self.order))
                .show_ui(ui, |ui| {
                    for order in &schema.orders {
                        changed |= ui
                            .selectable_value(&mut self.order, *order, order_name(*order))
                            .changed();
                    }
                });
            ui.add_space(4.0);
            changed |= ui.checkbox(&mut self.limited, "Limit to").changed();
            changed |= ui
                .add_enabled(
                    self.limited,
                    egui::TextEdit::singleline(&mut self.limit)
                        .desired_width(112.0)
                        .select_on_tab(),
                )
                .changed();
            ui.label("tracks");
        });
        ui.separator();
        changed |= self.rows.show(ui, root, schema, height);
        if changed {
            self.validate(Duration::from_millis(300));
        }
    }

    fn message(&self) -> String {
        if let Some(error) = &self.error {
            return error.clone();
        }
        if let Some(pending) = &self.pending {
            return match pending.operation {
                Operation::Save => "Saving…",
                Operation::Count => "Finding matches…",
                _ => "Loading rules…",
            }
            .into();
        }
        if self.copy.is_some() {
            return "Create an editable snapshot of the open result.".into();
        }
        match self.count {
            Some(1) => "1 track matches".into(),
            Some(n) => format!("{n} tracks match"),
            None => "Finding matches…".into(),
        }
    }

    pub fn show(&mut self, ctx: &egui::Context, library: &mut Library) -> bool {
        let colors = palette(ctx);
        if self.library_revision != library.source_revision() || self.poll(library) {
            return true;
        }
        // Avoid flashing the smaller loading dialog on fast local reads.
        if self.copy.is_none()
            && self.root.is_none()
            && self.error.is_none()
            && Instant::now() < self.show_loading
        {
            ctx.request_repaint_after(self.show_loading.saturating_duration_since(Instant::now()));
            return ctx.input(|i| i.key_pressed(egui::Key::Escape));
        }
        let copy = self.copy.is_some();
        let busy = self.pending.as_ref().map(|p| p.operation);
        let writing = busy == Some(Operation::Save);
        let loading = matches!(busy, Some(Operation::Schema | Operation::Load));
        let mut close = false;
        let screen = ctx.content_rect();
        let width = if copy {
            495.0
        } else {
            770.0_f32.min((screen.width() - 58.0).max(680.0))
        };
        let modal = egui::Modal::new(egui::Id::unique("smart-playlist"))
            .frame(
                egui::Frame::new()
                    .fill(colors.base)
                    .stroke(egui::Stroke::new(1.0, colors.line))
                    .corner_radius(6)
                    .inner_margin(16),
            )
            .backdrop_color(egui::Color32::from_black_alpha(90))
            .show(ctx, |ui| {
                ui.set_width(width.min((screen.width() - 42.0).max(270.0)));
                ui.spacing_mut().item_spacing = egui::vec2(6.0, 6.0);
                ui.spacing_mut().interact_size.y = 24.0;
                ui.label(
                    RichText::new(if copy {
                        "Save as regular playlist"
                    } else {
                        "Smart playlist"
                    })
                    .font(bold(17.0)),
                );
                ui.add_space(2.0);
                ui.add_enabled_ui(!writing && !loading && !self.reload && !self.uncertain, |ui| {
                    egui::ScrollArea::horizontal().id_salt("body").auto_shrink([false, true]).show(
                        ui,
                        |ui| {
                            ui.set_width(width);
                            self.fields(ui, library, (screen.height() - 265.0).clamp(44.0, 330.0));
                        },
                    );
                });
                self.evaluate(ctx, library);
                ui.separator();
                let enabled = !writing
                    && !loading
                    && !self.uncertain
                    && !self.reload
                    && !self.name.trim().is_empty()
                    && (copy || self.query.is_some());
                let message = self.message();
                let color = if self.error.is_some() {
                    colors.red
                } else {
                    colors.muted
                };
                ui.horizontal(|ui| {
                    let reserve = if copy {
                        166.0
                    } else {
                        254.0
                    };
                    ui.add_sized(
                        [(ui.available_width() - reserve).max(0.0), 32.0],
                        egui::Label::new(RichText::new(&message).color(color)).truncate(),
                    )
                    .on_hover_text(&message);
                    if !copy
                        && action(
                            ui,
                            if self.reload {
                                "Reload"
                            } else {
                                "Refresh"
                            },
                            false,
                            !writing && !loading && !self.uncertain,
                            82.0,
                        )
                    {
                        if self.reload {
                            self.load(library);
                        } else {
                            self.refresh(library);
                        }
                    }
                    if action(ui, "Save", true, enabled, 76.0) {
                        self.save(library);
                    }
                    if action(ui, "Cancel", false, !writing, 76.0) {
                        close = true;
                    }
                });
            });
        if self.pending.as_ref().is_some_and(|p| p.operation == Operation::Save) {
            return false;
        }
        close || modal.should_close()
    }
}
