mod style;
use super::*;
use ::musikcore::{Playlist, SourceId};
use style::{HEIGHT, INDENT, Row, Style};

const SECTION_GAP: f32 = 12.;

impl Browser {
    pub(super) fn begin_playlist_edit(
        &mut self,
        target: Option<i64>,
        name: String,
        source: Option<SourceId>,
    ) {
        self.category_focus = None;
        self.playlist_draft = Some(PlaylistDraft {
            target,
            name,
            revision: self.library.source_revision(),
            source,
            first_frame: true,
        });
    }
    fn playlist_editor(&mut self, ui: &mut Ui) {
        let draft = self.playlist_draft.as_mut().expect("playlist draft");
        let (_, rect) = ui.allocate_space(vec2(ui.available_width(), HEIGHT));
        let left = rect.left()
            + 6.
            + if draft.source.is_some() {
                INDENT
            } else {
                0.
            };
        let response = ui.put(
            rect.with_min_x(left).with_max_x(rect.right() - 6.),
            egui::TextEdit::singleline(&mut draft.name)
                .id(Id::unique("inline-playlist"))
                .align(egui::Align2::LEFT_CENTER)
                .hint_text("Playlist name")
                .select_on_tab(),
        );
        if draft.first_frame {
            response.request_focus();
            response.scroll_to_me(Some(Align::Center));
            draft.first_frame = false;
        }
        let enter =
            ui.input_mut(|input| input.consume_key(egui::Modifiers::NONE, egui::Key::Enter));
        let escape =
            ui.input_mut(|input| input.consume_key(egui::Modifiers::NONE, egui::Key::Escape));
        if enter && (draft.name.trim().is_empty() || self.library.writing()) {
            response.request_focus();
        }
        if escape || response.lost_focus() && !enter {
            self.playlist_draft = None;
        } else if enter && !draft.name.trim().is_empty() && !self.library.writing() {
            let result = if let Some(id) = draft.target {
                self.library.rename(id, draft.name.trim())
            } else {
                self.library.create_playlist(
                    draft.source.clone(),
                    draft.name.trim(),
                    &[],
                    "Playlist created.",
                )
            };
            if result.is_ok() {
                if draft.target.is_none()
                    && let Some(owner) = &draft.source
                {
                    self.library.browse.expanded.insert(owner.as_raw());
                }
                self.playlist_draft = None;
            }
            self.library.action(result);
        }
    }

    pub(super) fn sidebar(&mut self, ui: &mut Ui) {
        let style = Style {
            colors: palette(ui.ctx()),
            reduced: self.reduced_motion,
        };
        let tab = self.library.profiles().selected;
        let key = Id::unique(("navigation", tab));
        ui.spacing_mut().item_spacing = vec2(0., 0.);
        style.heading(ui, "Library");
        let (all, _) = style.row(
            ui,
            Row {
                id: key.with("all"),
                icon: Icon::Note,
                title: "All tracks",
                selected: self.library.browse.page == Page::Library
                    && self.library.browse.source.is_none(),
                nested: false,
                buttons: 0,
            },
        );
        if all.clicked() {
            self.search_at = None;
            self.restore_categories = true;
            self.selected.clear();
            self.scroll_to = Some(0);
            let result = self.library.open_unfiltered_library();
            self.library.action(result);
        }
        let (queue, _) = style.row(
            ui,
            Row {
                id: key.with("queue"),
                icon: Icon::Queue,
                title: "Now Playing",
                selected: self.library.browse.page == Page::Queue,
                nested: false,
                buttons: 0,
            },
        );
        let loading = self.library.remote_loading();
        let source = self.library.source_revision();
        let tracks = queue.dnd_hover_payload::<DraggedTrack>();
        let playlist = queue.dnd_hover_payload::<DraggedPlaylist>();
        if tracks.is_some() || playlist.is_some() {
            let valid = playlist.as_ref().is_some_and(|p| p.source == source)
                || tracks.as_ref().is_some_and(|drag| {
                    drag.source == source
                        && (drag.category.is_some()
                            || (drag.page != Page::Queue
                                && drag.page == self.library.browse.page
                                && drag.revision == self.library.browse.revision))
                });
            if !loading && valid && self.library.playback_ready() {
                ui.ctx().set_cursor_icon(egui::CursorIcon::Copy);
                ui.painter().rect_filled(
                    queue.rect,
                    4,
                    style.colors.drop_target.gamma_multiply(0.15),
                );
                if playlist.is_some() {
                    if let Some(drag) = queue.dnd_release_payload::<DraggedPlaylist>() {
                        let result = self.library.queue_playlist(drag.id);
                        self.library.playback_action(result);
                    }
                } else if let Some(drag) = queue.dnd_release_payload::<DraggedTrack>() {
                    let result = if let Some(query) = &drag.category {
                        self.library.run_category(
                            query.clone(),
                            CategoryAction::Queue(::musikcore::InsertPosition::Append),
                        )
                    } else {
                        self.library.queue_rows(&drag.rows, ::musikcore::InsertPosition::Append)
                    };
                    self.library.playback_action(result);
                }
            } else {
                ui.ctx().set_cursor_icon(egui::CursorIcon::NotAllowed);
            }
        }
        if queue.secondary_clicked() {
            self.queue_menu = self.library.queue().ok().filter(|queue| !queue.is_empty());
        }
        if let Some(shown) = &self.queue_menu {
            queue.context_menu(|ui| {
                ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
                if ui.button("Clear play queue").clicked() {
                    let result = self.library.clear_queue(shown);
                    self.library.playback_action(result);
                    ui.close();
                }
            });
            if !queue.context_menu_opened() {
                self.queue_menu = None;
            }
        }
        if queue.clicked() {
            self.navigate(Page::Queue);
        }

        self.search_field(ui, &style, loading);
        ui.add_space(SECTION_GAP);
        let writable = self.library.writable();
        egui::ScrollArea::vertical()
            .id_salt(("sidebar-playlists", tab))
            .auto_shrink([false, false])
            .show(ui, |ui| {
                style.heading(ui, "Browse by source");
                let playlists = self.library.browse.playlists.clone();
                let mut branches = std::collections::HashMap::<_, Vec<_>>::new();
                for entry in playlists.iter() {
                    if let Some(source) = &entry.source {
                        branches.entry(source.as_raw()).or_default().push(entry);
                    }
                }
                for source in self.library.browse.sources.clone() {
                    let owner = source.id.as_raw();
                    let id = key.with(("source", owner));
                    let children = branches.get(&owner).map(Vec::as_slice).unwrap_or_default();
                    let count = children.len();
                    let expanded = self.library.browse.expanded.contains(&owner);
                    let selected = self.library.browse.page == Page::Library
                        && self.library.browse.source.as_ref() == Some(&source.id);
                    let (row, hot) = style.row(
                        ui,
                        Row {
                            id,
                            icon: if source.label.contains("CD") {
                                Icon::Disc
                            } else {
                                Icon::Folder
                            },
                            title: source_name(&source.label),
                            selected,
                            nested: false,
                            buttons: usize::from(count > 0) + usize::from(writable),
                        },
                    );
                    let toggle = count > 0
                        && style
                            .button(ui, row.rect, id.with("toggle"), 0, 1., Some(expanded))
                            .clicked();
                    if writable {
                        let add = style.button(
                            ui,
                            row.rect,
                            id.with("add"),
                            usize::from(count > 0),
                            hot,
                            None,
                        );
                        self.playlist_menu(&add, Some(&source.id));
                    }
                    if row.clicked() || toggle {
                        if count > 0 && !self.library.browse.expanded.remove(&owner) {
                            self.library.browse.expanded.insert(owner);
                        }
                        if !selected {
                            self.library.clear_category_filters();
                            self.playlist_draft = None;
                            self.search_at = None;
                            self.restore_categories = true;
                            let result =
                                self.library.select_library_source(Some(source.id.clone()));
                            if result.is_ok() && self.library.browse.page != Page::Library {
                                self.navigate(Page::Library);
                            }
                            self.library.action(result);
                        }
                        ui.ctx().request_repaint();
                    }
                    let open = self.library.browse.expanded.contains(&owner);
                    let fraction = style.fade(ui, id.with("open"), open, 0.135);
                    if fraction > 0. && count > 0 {
                        /* reserve only the revealed height. child hit tests and painting
                        share a clip while the rows keep their natural height. */
                        let height = HEIGHT * count as f32;
                        let (_, clip) =
                            ui.allocate_space(vec2(ui.available_width(), height * fraction));
                        let mut branch = ui.new_child(
                            UiBuilder::new()
                                .id_salt(id)
                                .max_rect(clip.with_max_y(clip.top() + height)),
                        );
                        branch.shrink_clip_rect(clip);
                        for entry in children {
                            self.playlist_row(
                                &mut branch,
                                &style,
                                id,
                                entry,
                                Some(&source.id),
                                writable,
                            );
                        }
                    }
                    self.new_playlist_row(ui, Some(&source.id));
                }
                ui.add_space(SECTION_GAP);
                let heading = style.heading(ui, "Playlists");
                if writable {
                    let add = style.button(ui, heading, Id::unique("new-playlist"), 0, 1., None);
                    self.playlist_menu(&add, None);
                }
                self.new_playlist_row(ui, None);
                for playlist in playlists.iter() {
                    if self.library.browse.source.is_none() || playlist.source.is_none() {
                        self.playlist_row(ui, &style, key, playlist, None, writable);
                    }
                }
            });
    }

    fn new_playlist_row(&mut self, ui: &mut Ui, source: Option<&SourceId>) {
        if self
            .playlist_draft
            .as_ref()
            .is_some_and(|draft| draft.target.is_none() && draft.source.as_ref() == source)
        {
            self.playlist_editor(ui);
        }
    }

    fn playlist_menu(&mut self, add: &egui::Response, source: Option<&SourceId>) {
        egui::Popup::menu(add).align(egui::RectAlign::BOTTOM_END).show(|ui| {
            ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
            ui.add_enabled_ui(!self.library.writing(), |ui| {
                if ui.button("Regular playlist").clicked() {
                    self.begin_playlist_edit(None, String::new(), source.cloned());
                    ui.close();
                }
                if ui
                    .add_enabled(
                        self.library.supports_smart_playlists(),
                        egui::Button::new("Smart playlist"),
                    )
                    .clicked()
                {
                    self.playlist_draft = None;
                    self.dialogs.smart =
                        Some(crate::smart::Editor::create(&self.library, source.cloned()));
                    ui.close();
                }
            });
        });
    }

    fn playlist_row(
        &mut self,
        ui: &mut Ui,
        style: &Style,
        parent: Id,
        playlist: &Playlist,
        branch: Option<&SourceId>,
        writable: bool,
    ) {
        let id = playlist.id.as_raw();
        if self
            .playlist_draft
            .as_ref()
            .is_some_and(|draft| draft.target == Some(id) && draft.source.as_ref() == branch)
        {
            self.playlist_editor(ui);
            return;
        }
        let nested = branch.is_some();
        let selected = self.library.browse.page == Page::Playlist(id)
            && self.library.browse.nested_playlist == nested;
        let smart = playlist.kind == ::musikcore::PlaylistKind::Smart;
        let (response, _) = style.row(
            ui,
            Row {
                id: parent.with(("playlist", id)),
                icon: if smart {
                    Icon::SmartPlaylist
                } else {
                    Icon::Playlist
                },
                title: &playlist.name,
                selected,
                nested,
                buttons: 0,
            },
        );
        let library_revision = self.library.source_revision();
        if response.drag_started() {
            response.dnd_set_drag_payload(DraggedPlaylist {
                source: library_revision,
                id: playlist.id.as_raw(),
            });
        }
        let revision = self.library.browse.revision;
        let page = self.library.browse.page;

        let writable = writable && !self.library.writing();
        let owner = playlist.source.as_ref().map(|source| source.as_raw());
        let allowed = |drag: &DraggedTrack| {
            drag.playlist_compatible
                && drag.source == library_revision
                && (drag.category.is_some() || (drag.page == page && drag.revision == revision))
                && writable
                && !smart
                && owner.is_none_or(|id| drag.source_id == Some(id))
        };
        let hovering = response.dnd_hover_payload::<DraggedTrack>();
        if hovering.as_ref().is_some_and(|drag| !allowed(drag)) {
            ui.ctx().set_cursor_icon(egui::CursorIcon::NotAllowed);
        }
        let drag = hovering.filter(|drag| allowed(drag));

        if drag.is_some() {
            ui.painter().rect_filled(
                response.rect,
                4,
                style.colors.drop_target.gamma_multiply(0.20),
            );
            ui.ctx().set_cursor_icon(egui::CursorIcon::Copy);
        }
        if response.clicked() {
            self.library.browse.nested_playlist = nested;
            if page != Page::Playlist(id) {
                self.navigate(Page::Playlist(id));
            }
        }
        response.context_menu(|ui| {
            ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
            if self.library.playback_ready() && ui.button("Add to queue").clicked() {
                let result = self.library.queue_playlist(playlist.id.as_raw());
                self.library.playback_action(result);
                ui.close();
            }
            if smart && self.library.supports_smart_playlists() {
                if ui.button("Edit rules…").clicked() {
                    self.playlist_draft = None;
                    self.dialogs.smart =
                        Some(crate::smart::Editor::new(&self.library, Some(playlist.id.clone())));
                    ui.close();
                }
                if selected
                    && self.library.open_snapshot(playlist.id.as_raw(), revision).is_some()
                    && ui.button("Save as regular playlist…").clicked()
                {
                    self.dialogs.smart = Some(crate::smart::Editor::copy(&self.library, playlist));
                    ui.close();
                }
                ui.separator();
            }
            if !writable {
                return;
            }
            if ui.button("Rename playlist").clicked() {
                self.begin_playlist_edit(
                    Some(playlist.id.as_raw()),
                    playlist.name.clone(),
                    branch.cloned(),
                );
                ui.close();
            }
            if ui.button("Delete playlist").clicked() {
                self.dialogs.open(Editor::Delete(playlist.id.as_raw(), playlist.name.clone()));
                ui.close();
            }
        });
        if let Some(drag) = response.dnd_release_payload::<DraggedTrack>()
            && allowed(&drag)
        {
            self.library.notice = None;
            let result = if let Some(query) = &drag.category {
                self.library
                    .run_category(query.clone(), CategoryAction::Append(playlist.id.as_raw()))
            } else {
                self.library.playlist_selection(&drag.rows).and_then(|tracks| {
                    self.library.append_selection(playlist.id.as_raw(), &tracks, false)
                })
            };
            self.library.action(result);
        }
    }
    fn search_field(&mut self, ui: &mut Ui, style: &Style, loading: bool) {
        let colors = style.colors;
        let id = egui::Id::unique("library-search");
        let (_, bounds) = ui.allocate_space(vec2(ui.available_width(), HEIGHT));
        let geometry =
            crate::geometry::SearchField::new(bounds, !self.library.browse.filter.is_empty());
        let mut search = ui.new_child(
            UiBuilder::new().max_rect(geometry.search).layout(Layout::left_to_right(Align::Center)),
        );
        let ui = &mut search;
        ui.shrink_clip_rect(geometry.search);
        ui.spacing_mut().interact_size.y = geometry.input.height();

        if loading {
            let status = "Loading…";
            let mut label = geometry.search.shrink2(vec2(8.0, 0.0));
            if !self.reduced_motion {
                let center = pos2(label.left() + 8.0, label.center().y);
                let spinner = Rect::from_center_size(center, vec2(16.0, 16.0));
                ui.put(spinner, egui::Spinner::new().size(16.0).color(colors.accent));
                label.min.x += 22.0;
            }
            clipped_text(ui.painter(), label, status, colors.muted, 13.0, false);
            return;
        }
        /* resolve the background after the editor handles focus and keyboard input. */
        let background = ui.painter().add(egui::Shape::Noop);
        style.icon(ui, bounds, Icon::Search, colors.text);
        ui.visuals_mut().weak_text_color = Some(colors.text);
        let escape = self.dialogs.open.is_none()
            && self.dialogs.smart.is_none()
            && ui.memory(|m| m.has_focus(id) || m.had_focus_last_frame(id))
            && ui.input_mut(|i| i.consume_key(egui::Modifiers::NONE, egui::Key::Escape));
        let response = ui.put(
            geometry.input,
            egui::TextEdit::singleline(&mut self.library.browse.filter)
                .id(id)
                .hint_text("Search...")
                .text_color(colors.text)
                .font(row_font(false))
                .frame(Frame::NONE.inner_margin(egui::Margin {
                    left: style::LABEL_LEFT,
                    /* center the visible letters beside the magnifier at fractional zoom. */
                    top: 1,
                    ..Default::default()
                }))
                .align(egui::Align2::LEFT_CENTER)
                .select_on_tab(),
        );
        if ui.input(|i| i.modifiers.command && i.key_pressed(egui::Key::F)) {
            response.request_focus();
        }
        if response.has_focus() {
            self.category_focus = None;
        }
        let mut changed = response.changed();
        if escape
            || (!self.library.browse.filter.is_empty()
                && ui
                    .put(geometry.clear, egui::Button::new("×").frame(false))
                    .on_hover_text("Clear search")
                    .clicked())
        {
            self.library.browse.filter.clear();
            changed = true;
            if escape {
                response.surrender_focus();
            } else {
                response.request_focus();
            }
            self.restore_categories = true;
        }
        ui.painter().set(
            background,
            style.search_background(ui, bounds, id, !self.library.browse.filter.is_empty()),
        );
        if response.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter)) {
            self.search_at = Some(Instant::now());
        }
        if changed
            && !self.library.browse.filter.is_empty()
            && self.library.browse.page != Page::Library
        {
            self.search_at = None;
            let result = self.library.select_library_source(None);
            if result.is_ok() {
                self.library.clear_category_filters();
                self.navigate(Page::Library);
            } else {
                self.library.action(result);
            }
        } else if changed {
            self.search_at = Some(Instant::now() + SEARCH_DELAY);
            ui.ctx().request_repaint_after(SEARCH_DELAY);
        }
    }
}
