use super::*;

impl Browser {
    fn selection_rows(&self) -> Vec<usize> {
        self.selected.rows.iter().copied().collect()
    }
    pub(super) fn selection_source(&self, rows: &[usize]) -> Option<i32> {
        if self.library.browse.page == Page::Library && self.library.browse.source.is_some() {
            return self.library.browse.source.as_ref().map(|source| source.as_raw());
        }
        let mut sources =
            rows.iter().map(|row| self.library.row(*row).and_then(|track| track.source_id));
        let source = sources.next().flatten()?;
        sources.all(|other| other == Some(source)).then_some(source)
    }
    pub(super) fn cell_rects(&self, rect: Rect) -> Vec<(Column, Rect)> {
        // Reserve a trailing library label in the queue without changing the
        // order and width preferences shared by the five browse columns.
        let library_width = if self.library.browse.page == Page::Queue {
            (rect.width() * 0.18).min(180.0)
        } else {
            0.0
        };
        let available = (rect.width() - 56.0 - library_width).max(0.0);
        let minimum = 28.0_f32.min(available / 5.0);
        let number = 38.0_f32.min(available - 4.0 * minimum);
        let time = 64.0_f32.min(available - number - 3.0 * minimum);
        let extra = available - number - time - 3.0 * minimum;
        let mut x = rect.left() + 8.0;
        let mut cells: Vec<_> = self
            .columns
            .iter()
            .map(|column| {
                let width = match self.column_shares {
                    Some(shares) => {
                        minimum + shares[*column as usize] * (available - 5.0 * minimum)
                    }
                    None => match column {
                        Column::Number => number,
                        Column::Title => minimum + extra * 2.0 / 4.4,
                        Column::Artist | Column::Album => minimum + extra * 1.2 / 4.4,
                        Column::Time => time,
                        Column::Library => unreachable!("queue-only column"),
                    },
                };
                let cell = Rect::from_min_size(pos2(x, rect.top()), vec2(width, rect.height()));
                x += width + 10.0;
                (*column, cell)
            })
            .collect();
        if library_width > 10.0 {
            cells.push((
                Column::Library,
                Rect::from_min_size(pos2(x, rect.top()), vec2(library_width - 10.0, rect.height())),
            ));
        }
        cells
    }
    pub(super) fn tracks(&mut self, ui: &mut Ui, loading: bool) {
        let colors = palette(ui.ctx());
        let width = ui.available_width();
        let (header, _) = ui.allocate_exact_size(vec2(width, 26.0), Sense::hover());
        ui.painter().rect_filled(header, 0, colors.tile);

        let columns = self.cell_rects(header);
        if let Some((Column::Library, cell)) = columns.last() {
            clipped_text(ui.painter(), *cell, Column::Library.label(), colors.muted, 12.0, false);
        }
        let cells = &columns[..self.columns.len()];
        for (index, &(column, rect)) in cells.iter().enumerate() {
            /* grow the control around the label to preserve alignment with
            track cells while leaving breathing room inside the hover fill. */
            let mut control = rect.expand2(vec2(HEADER_HORIZONTAL_PADDING, 0.0));
            if let Some(&(next, neighbor)) = cells.get(index + 1) {
                let divider = Rect::from_min_max(
                    pos2(rect.right(), rect.top()),
                    pos2(neighbor.left() - HEADER_HORIZONTAL_PADDING, rect.bottom()),
                );
                control.max.x = divider.left();
                let handle = ui
                    .interact(
                        divider,
                        Id::unique(("column-divider", column.label())),
                        Sense::drag(),
                    )
                    .on_hover_cursor(egui::CursorIcon::ResizeHorizontal);
                if handle.dragged() {
                    let available: f32 = cells.iter().map(|(_, cell)| cell.width()).sum();
                    let minimum = 28.0_f32.min(available / 5.0);
                    let flexible = available - 5.0 * minimum;
                    if flexible > 0.0 {
                        let delta = handle.drag_delta().x.clamp(
                            -(rect.width() - minimum).max(0.0),
                            (neighbor.width() - minimum).max(0.0),
                        );
                        // Store the flexible width by column so it follows the heading when moved.
                        let mut shares = [0.0; 5];
                        for &(key, cell) in cells {
                            shares[key as usize] = (cell.width() - minimum).max(0.0) / flexible;
                        }
                        shares[column as usize] += delta / flexible;
                        shares[next as usize] -= delta / flexible;
                        self.column_shares = Some(shares);
                    }
                }
            }
            let response = ui.interact(
                control,
                Id::unique(("column", column.label())),
                Sense::click_and_drag(),
            );
            response.widget_info(|| {
                egui::WidgetInfo::labeled(egui::Role::Button, true, column.label())
            });
            if !loading && response.hovered() {
                ui.painter().rect_filled(control, 2, colors.text.gamma_multiply(0.07));
            }
            ui.painter().line_segment(
                [
                    pos2(rect.right() + 4.0, rect.top() + 4.0),
                    pos2(rect.right() + 4.0, rect.bottom() - 4.0),
                ],
                Stroke::new(1.0, colors.line),
            );
            let sorted = self.library.browse.page == Page::Library
                && Some(self.library.browse.order) == column.order();
            let label = column.label();
            let ink = if response.dragged() {
                colors.muted.gamma_multiply(0.55)
            } else {
                colors.muted
            };
            let right = column == Column::Time;
            let label_rect = if sorted && right {
                rect.with_max_x(rect.right() - 10.0)
            } else {
                rect
            };
            clipped_text(ui.painter(), label_rect, label, ink, 12.0, right);
            if sorted {
                let x = if right {
                    label_rect.right() + 7.0
                } else {
                    rect.left()
                        + ui.painter()
                            .layout_no_wrap(label.into(), FontId::proportional(12.0), colors.muted)
                            .size()
                            .x
                        + 7.0
                };
                let y = rect.center().y;
                let sign = if self.library.browse.descending {
                    1.0
                } else {
                    -1.0
                };
                ui.painter().add(egui::Shape::convex_polygon(
                    vec![
                        pos2(x - 3.0, y - sign * 2.0),
                        pos2(x + 3.0, y - sign * 2.0),
                        pos2(x, y + sign * 2.0),
                    ],
                    colors.muted,
                    Stroke::NONE,
                ));
            }
            if !loading
                && response.clicked()
                && self.library.browse.page == Page::Library
                && let Some(order) = column.order()
            {
                if sorted {
                    self.library.browse.descending = !self.library.browse.descending;
                } else {
                    self.library.browse.order = order;
                    self.library.browse.descending = false;
                }
                let result = self.library.refresh_track_order();
                self.library.action(result);
            }
            response.dnd_set_drag_payload(DraggedColumn(column));
            if response.dragged()
                && let Some(pointer) = ui.ctx().pointer_interact_pos()
            {
                let painter = ui.ctx().layer_painter(egui::LayerId::new(
                    egui::Order::Tooltip,
                    Id::unique("column-drag"),
                ));
                let bounds = ui.ctx().content_rect();
                let size = vec2(rect.width().clamp(56.0, 112.0), header.height());
                let offset = vec2(12.0, 14.0);
                let mut corner = pointer + offset;
                if corner.x + size.x > bounds.right() {
                    corner.x = pointer.x - offset.x - size.x;
                }
                if corner.y + size.y > bounds.bottom() {
                    corner.y = pointer.y - offset.y - size.y;
                }
                let preview = Rect::from_min_size(corner, size);
                painter.rect_filled(preview, 3, colors.tile);
                painter.rect_stroke(
                    preview,
                    3,
                    Stroke::new(1.0, colors.muted),
                    egui::StrokeKind::Inside,
                );
                clipped_text(
                    &painter,
                    preview.shrink2(vec2(8.0, 0.0)),
                    label,
                    colors.text,
                    12.0,
                    right,
                );
                ui.ctx().set_cursor_icon(egui::CursorIcon::Grabbing);
            }
        }
        // Resolve one insertion slot for the whole header, including divider hit areas.
        if let Some(drag) = egui::DragAndDrop::payload::<DraggedColumn>(ui.ctx())
            && let Some(pointer) = ui.ctx().pointer_interact_pos().filter(|p| header.contains(*p))
            && let Some(from) = self.columns.iter().position(|key| *key == drag.0)
        {
            let slot = cells.partition_point(|(_, rect)| rect.center().x < pointer.x);
            let to = slot - usize::from(from < slot);
            if from != to {
                let x = cells.get(slot).map_or_else(
                    || cells.last().unwrap().1.right() + HEADER_HORIZONTAL_PADDING,
                    |(_, rect)| rect.left() - HEADER_HORIZONTAL_PADDING,
                );
                ui.painter().vline(x, header.y_range(), Stroke::new(2.0, colors.drop_target));
                if ui.input(|input| input.pointer.primary_released()) {
                    egui::DragAndDrop::take_payload::<DraggedColumn>(ui.ctx());
                    model::move_row(&mut self.columns, from, to);
                }
            }
        }
        ui.spacing_mut().item_spacing.y = 0.0;
        if loading {
            let rows = (ui.available_height() / ROW_HEIGHT) as usize;
            for index in 0..rows {
                let (rect, _) = ui.allocate_exact_size(vec2(width, ROW_HEIGHT), Sense::hover());
                row_surface(ui, rect, index, false, false, false);
                for &(column, header_cell) in &columns {
                    let cell = header_cell.with_min_y(rect.top()).with_max_y(rect.bottom());
                    track_placeholder(ui, index, column, cell);
                }
            }
            return;
        }
        let count = self.library.count();
        let mut play = None;
        let mut reorder = None;
        let mut remove = None;
        let mut jump = std::mem::take(&mut self.jump_revealed_track);
        let page = self.library.browse.page;
        let tab = (page != Page::Queue).then_some(self.library.settings().selected);
        let scroll_id = ("tracks", tab, page);
        let state_id = ui.make_persistent_id(scroll_id);
        let mut scroll =
            egui::ScrollArea::vertical().id_salt(scroll_id).auto_shrink([false, false]);
        let requested_row = self.scroll_to.take();
        if requested_row.is_some() {
            self.revealed_track_row = requested_row.filter(|_| jump);
        }
        if let Some(row) = self.revealed_track_row.filter(|row| *row < count) {
            let height = ui.available_height().max(ROW_HEIGHT);
            let offset = egui::scroll_area::State::load(ui.ctx(), state_id)
                .map_or(0.0, |state| state.unclamped_offset().y);
            let top = row as f32 * ROW_HEIGHT;
            if jump || top < offset || top + ROW_HEIGHT > offset + height + 0.5 {
                // Clear the old animation and keep the row visible as the layout settles.
                egui::scroll_area::State::default().store(ui.ctx(), state_id);
                let max_offset = (count as f32 * ROW_HEIGHT - height).max(0.0);
                let target = top + (ROW_HEIGHT - height) * 0.5;
                scroll =
                    scroll.animated(false).vertical_scroll_offset(target.clamp(0.0, max_offset));
                jump = true;
            }
        } else if let Some(row) = requested_row
            && (row < self.viewport.start || row >= self.viewport.end || row == 0)
        {
            scroll = scroll.vertical_scroll_offset(row as f32 * ROW_HEIGHT);
        }
        let table_id =
            Id::unique(("track-list", self.library.source_revision(), self.library.browse.page));
        let table_focus = ui.interact(
            ui.available_rect_before_wrap(),
            table_id,
            Sense::focusable_noninteractive(),
        );
        table_focus.widget_info(|| egui::WidgetInfo::labeled(egui::Role::ListBox, true, "Tracks"));
        if std::mem::take(&mut self.focus_revealed_track) {
            table_focus.request_focus();
        }
        if table_focus.has_focus() {
            ui.memory_mut(|m| {
                m.set_focus_lock_filter(
                    table_id,
                    egui::EventFilter {
                        vertical_arrows: true,
                        horizontal_arrows: true,
                        ..Default::default()
                    },
                )
            });
        }
        let focus_row = self.selected.focus.filter(|_| table_focus.has_focus());
        if table_focus.has_focus()
            && ui.input(|input| input.modifiers.command && input.key_pressed(egui::Key::A))
        {
            self.selected.all(count);
        }

        scroll.show_rows(ui, ROW_HEIGHT, count, |ui, range| {
            self.viewport = range.clone();
            if jump {
                self.library.jump_viewport(range.clone(), ui.ctx());
            } else {
                self.library.viewport(range.clone(), ui.ctx());
            }
            for index in range {
                ui.push_id(index, |ui| {
                    let (rect, _) = ui.allocate_exact_size(vec2(width, ROW_HEIGHT), Sense::hover());
                    let response = ui.interact(
                        rect,
                        Id::unique((
                            "track-row",
                            self.library.source_revision(),
                            self.library.browse.page,
                            index,
                        )),
                        Sense::CLICK | Sense::DRAG,
                    );
                    let id = self.library.ids()[index];
                    let selected = self.selected.rows.contains(&index);
                    let playing = self.library.playing_in_view()
                        && if self.library.browse.page == Page::Queue {
                            self.library.current_queue_row() == Some(index)
                        } else {
                            self.library.playing.id == id
                        };
                    let cached = self.library.row(index);
                    let row = cached.or_else(|| playing.then_some(&self.library.playing));
                    let (library_name, unavailable) = match cached {
                        Some(row) => (row.library_name.as_deref(), row.unavailable),
                        None => self.library.queue_library(index),
                    };
                    let title = match row {
                        _ if unavailable => "Unavailable",
                        None => "Loading track",
                        Some(row) if row.title.is_empty() => "Untitled track",
                        Some(row) => &row.title,
                    };
                    response.widget_info(|| {
                        egui::WidgetInfo::selected(
                            egui::Role::ListBoxOption,
                            ui.is_enabled(),
                            selected,
                            title,
                        )
                    });
                    if unavailable && !selected && !playing {
                        ui.painter().rect_filled(rect, 0, colors.red.gamma_multiply(0.14));
                    }
                    let (color, muted) =
                        row_surface(ui, rect, index, selected, playing, response.hovered());
                    for &(column, header_cell) in &columns {
                        let cell = header_cell.with_min_y(rect.top()).with_max_y(rect.bottom());
                        let value = match (column, row) {
                            (Column::Library, _) if unavailable || library_name.is_some() => {
                                Cow::Borrowed(library_name.unwrap_or("offline"))
                            }
                            _ if unavailable => {
                                track_placeholder(ui, index, column, cell);
                                continue;
                            }
                            (Column::Number, _) => Cow::Owned((index + 1).to_string()),
                            (Column::Title, Some(_)) => Cow::Borrowed(title),
                            (Column::Library, Some(_)) => continue,
                            (Column::Artist, Some(row)) => Cow::Borrowed(row.artist.as_str()),
                            (Column::Album, Some(row)) => Cow::Borrowed(row.album.as_str()),
                            (Column::Time, Some(row)) => Cow::Owned(model::time(row.duration)),
                            (_, None) if self.library.failed(index) => {
                                if column != Column::Title {
                                    continue;
                                }
                                Cow::Borrowed("Could not load track")
                            }
                            (_, None) => {
                                track_placeholder(ui, index, column, cell);
                                continue;
                            }
                        };
                        let elided = clipped_text_font(
                            ui.painter(),
                            cell,
                            &value,
                            if column == Column::Title {
                                color
                            } else {
                                muted
                            },
                            row_font(playing),
                            column == Column::Time,
                        );
                        if elided {
                            ui.interact(
                                cell,
                                ui.scope_id().with(("cell-tooltip", column.label())),
                                Sense::hover(),
                            )
                            .on_hover_text(value.as_ref());
                        }
                    }
                    if response.clicked() || response.secondary_clicked() || response.drag_started()
                    {
                        let modifiers = ui.input(|input| input.modifiers);
                        if response.clicked() || !selected {
                            self.selected.select(
                                index,
                                modifiers.shift,
                                modifiers.command || modifiers.ctrl,
                            );
                        }
                        self.category_focus = None;
                        table_focus.request_focus();
                    }
                    if response.double_clicked() {
                        play = Some((index, id));
                    }
                    if selected && table_focus.has_focus() {
                        if !playing {
                            ui.painter().rect_stroke(
                                rect.shrink(0.5),
                                4,
                                Stroke::new(1.0, color),
                                egui::StrokeKind::Inside,
                            );
                        }
                        if self.selected.focus == Some(index)
                            && ui.input(|i| i.key_pressed(egui::Key::Enter))
                        {
                            play = Some((index, id));
                        }
                    }
                    if row.is_some() || unavailable {
                        if response.drag_started() {
                            let rows: Vec<_> = self.selected.rows.iter().copied().collect();
                            response.dnd_set_drag_payload(DraggedTrack {
                                source: self.library.source_revision(),
                                source_id: self.selection_source(&rows),
                                playlist_compatible: self
                                    .library
                                    .playlist_compatible(rows.iter().copied()),
                                revision: self.library.browse.revision,
                                page: self.library.browse.page,
                                row: index,
                                rows,
                                category: None,
                                title: if self.selected.rows.len() > 1 {
                                    format!("{} tracks", self.selected.rows.len())
                                } else {
                                    title.to_owned()
                                },
                            });
                        }
                        let available = !unavailable;
                        response.context_menu(|ui| {
                            let queue = self.library.browse.page == Page::Queue;
                            let can_queue = !queue && self.library.playback_ready();
                            ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
                            if available
                                && (!queue || self.selected.rows.len() == 1)
                                && ui.button("Play").clicked()
                            {
                                if self.selected.rows.len() > 1 {
                                    let result = self.library.play_rows(&self.selection_rows());
                                    self.library.playback_action(result);
                                } else {
                                    play = Some((index, id));
                                }
                                ui.close();
                            }
                            if can_queue && ui.button("Play next").clicked() {
                                let rows = self.selection_rows();
                                let result = self
                                    .library
                                    .queue_rows(&rows, ::musikcore::InsertPosition::PlayNext);
                                self.library.playback_action(result);
                                ui.close();
                            }
                            if can_queue && ui.button("Add to queue").clicked() {
                                let rows = self.selection_rows();
                                let result = self
                                    .library
                                    .queue_rows(&rows, ::musikcore::InsertPosition::Append);
                                self.library.playback_action(result);
                                ui.close();
                            }
                            if available
                                && !self.library.writing()
                                && self
                                    .library
                                    .playlist_compatible(self.selected.rows.iter().copied())
                                && ui.button("Add to playlist").clicked()
                            {
                                let rows = self.selection_rows();
                                match self.library.playlist_selection(&rows) {
                                    Ok(tracks) => self.dialogs.open(Editor::AddToPlaylist {
                                        tracks,
                                        source: self.selection_source(&rows),
                                        selected: None,
                                    }),
                                    Err(error) => self.library.action(Err(error)),
                                }
                                ui.close();
                            }
                            if self.library.mutable_rows() {
                                if ui
                                    .button(if self.library.browse.page == Page::Queue {
                                        "Remove from queue"
                                    } else {
                                        "Remove from playlist"
                                    })
                                    .clicked()
                                {
                                    remove = Some(index);
                                    ui.close();
                                }
                                if let Some(&first) = self.selected.rows.first()
                                    && first > 0
                                    && ui.button("Move up").clicked()
                                {
                                    reorder = Some((self.selection_rows(), first - 1));
                                    ui.close();
                                }
                                if let Some(&last) = self.selected.rows.last()
                                    && last + 1 < count
                                    && ui.button("Move down").clicked()
                                {
                                    reorder = Some((self.selection_rows(), last + 2));
                                    ui.close();
                                }
                            }
                        });
                    }
                    let allowed = |drag: &DraggedTrack| {
                        drag.source == self.library.source_revision()
                            && drag.revision == self.library.browse.revision
                            && drag.page == self.library.browse.page
                            && self.library.mutable_rows()
                            && drag.category.is_none()
                            && !self.library.writing()
                    };
                    if let Some(drag) =
                        response.dnd_hover_payload::<DraggedTrack>().filter(|d| allowed(d))
                    {
                        let after = ui.input(|i| {
                            i.pointer.hover_pos().is_some_and(|p| p.y >= rect.center().y)
                        });
                        let target = model::insertion_position(drag.row, index, after);
                        if target != drag.row {
                            let y = if after {
                                rect.bottom()
                            } else {
                                rect.top()
                            };
                            ui.painter().line_segment(
                                [pos2(rect.left(), y), pos2(rect.right(), y)],
                                Stroke::new(2.0, colors.drop_target),
                            );
                        }
                    }
                    if let Some(drag) =
                        response.dnd_release_payload::<DraggedTrack>().filter(|d| allowed(d))
                    {
                        let after = ui.input(|i| {
                            i.pointer.hover_pos().is_some_and(|p| p.y >= rect.center().y)
                        });
                        reorder = Some((drag.rows.clone(), index + usize::from(after)));
                    }
                });
            }
        });
        if count == 0 {
            ui.painter().with_clip_rect(table_focus.rect).text(
                table_focus.rect.center(),
                egui::Align2::CENTER_CENTER,
                if self.library.browse.searching {
                    "Loading…"
                } else if self.library.browse.page == Page::Queue {
                    "The play queue is empty."
                } else if matches!(self.library.browse.page, Page::Playlist(_)) {
                    if self.library.mutable_rows() {
                        "Drag a track onto this playlist to add it."
                    } else {
                        "No tracks match this smart playlist."
                    }
                } else if self.library.browse.filter.is_empty() {
                    "No tracks. Add a music folder to get started."
                } else {
                    "No matching tracks."
                },
                egui::TextStyle::Body.resolve(ui.style()),
                colors.muted,
            );
        }
        if let Some(index) = focus_row {
            let next = ui.input(|i| {
                if i.key_pressed(egui::Key::ArrowDown) {
                    Some((index + 1).min(count.saturating_sub(1)))
                } else if i.key_pressed(egui::Key::ArrowUp) {
                    Some(index.saturating_sub(1))
                } else if i.key_pressed(egui::Key::Home) {
                    Some(0)
                } else if i.key_pressed(egui::Key::End) {
                    count.checked_sub(1)
                } else {
                    None
                }
            });
            if let Some(next) = next {
                /* own navigation must consume egui's spatial focus move too. */
                ui.memory_mut(|m| m.move_focus(egui::FocusDirection::None));
                let modifiers = ui.input(|input| input.modifiers);
                if (modifiers.command || modifiers.ctrl) && !modifiers.shift {
                    self.selected.focus = Some(next);
                } else {
                    self.selected.select(
                        next,
                        modifiers.shift,
                        modifiers.command || modifiers.ctrl,
                    );
                }
                self.scroll_to = Some(next);
            }
        }
        if let Some((rows, insertion)) = reorder {
            match self.library.reorder_rows(&rows, insertion) {
                Ok(rows) => {
                    self.selected.clear();
                    for row in rows {
                        self.selected.select(row, false, true);
                    }
                }
                Err(error) if page == Page::Queue => self.library.activity.append(&error),
                Err(error) => self.library.report(error, true, false),
            }
        }
        if remove.is_some()
            || table_focus.has_focus()
                && ui.input(|input| {
                    input.key_pressed(egui::Key::Delete) || input.key_pressed(egui::Key::Backspace)
                })
                && self.library.mutable_rows()
                && !self.selected.rows.is_empty()
        {
            let rows = self.selected.rows.iter().copied().collect::<Vec<_>>();
            let result = self.library.remove_rows(&rows);
            if result.is_ok() {
                self.selected.clear();
            }
            if page == Page::Queue {
                self.library.playback_action(result);
            } else {
                self.library.action(result);
            }
        }
        if let Some((row, id)) = play {
            let result = self.library.play(row, id);
            self.library.playback_action(result);
        }
        if let Some(drag) = egui::DragAndDrop::payload::<DraggedTrack>(ui.ctx())
            && let Some(pointer) = ui.input(|i| i.pointer.hover_pos())
        {
            let painter = ui
                .ctx()
                .layer_painter(egui::LayerId::new(egui::Order::Tooltip, Id::unique("track-drag")));
            let rect = Rect::from_min_size(pointer + vec2(12.0, 12.0), vec2(190.0, 30.0));
            painter.rect_filled(rect, 4, colors.panel);
            widgets::glyph(&painter, rect.min + vec2(15.0, 15.0), Icon::Note, colors.accent, 16.0);
            clipped_text(
                &painter,
                rect.shrink2(vec2(32.0, 0.0)),
                &drag.title,
                colors.text,
                12.0,
                false,
            );
        }
    }
}
