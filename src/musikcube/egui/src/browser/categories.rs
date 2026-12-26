use super::*;

impl Browser {
    pub(super) fn category_keyboard(&mut self, ui: &mut Ui) {
        if ui.input(|input| input.modifiers.command && input.key_pressed(egui::Key::F)) {
            self.category_focus = None;
        }
        let Some(field) = self.category_focus else {
            return;
        };
        if self.dialogs.open.is_some()
            || self.dialogs.smart.is_some()
            || self.playlist_draft.is_some()
            || self.library.browse.page != Page::Library
        {
            return;
        }
        let events = ui.input_mut(|input| {
            let mut claimed = Vec::new();
            input.events.retain(|event| {
                let owned = matches!(
                    event,
                    egui::Event::Text(_)
                        | egui::Event::Key {
                            key: egui::Key::Backspace | egui::Key::Escape | egui::Key::Enter,
                            pressed: true,
                            ..
                        }
                );
                if owned {
                    claimed.push(event.clone());
                }
                !owned
            });
            claimed
        });
        let mut text = self.library.browse.categories[field].name_filter.clone();
        let previous = text.clone();
        for event in events {
            match event {
                egui::Event::Text(value) => text.push_str(&value),
                egui::Event::Key {
                    key: egui::Key::Backspace,
                    pressed: true,
                    ..
                } => {
                    text.pop();
                }
                egui::Event::Key {
                    key: egui::Key::Escape,
                    pressed: true,
                    ..
                } => text.clear(),
                egui::Event::Key {
                    key: egui::Key::Enter,
                    pressed: true,
                    ..
                } if !self.library.browse.searching => {
                    let result = self
                        .library
                        .category_query()
                        .and_then(|query| self.library.run_category(query, CategoryAction::Play));
                    self.library.playback_action(result);
                }
                _ => {}
            }
        }
        if text != previous {
            self.library.filter_category(field, text);
            self.search_at = Some(Instant::now() + SEARCH_DELAY);
            ui.ctx().request_repaint_after(SEARCH_DELAY);
        }
    }
    pub(super) fn categories(&mut self, ui: &mut Ui, loading: bool) {
        let colors = palette(ui.ctx());
        let height = self.category_height.clamp(72.0, (ui.available_height() - 150.0).max(72.0));
        let mut changed = false;
        ui.allocate_ui_with_layout(
            vec2(ui.available_width(), height),
            Layout::left_to_right(Align::Min),
            |ui| {
                ui.spacing_mut().item_spacing.x = 8.0;
                let width = (ui.available_width() - 16.0) / 3.0;
                for i in 0..3 {
                    ui.push_id(i, |ui| {
                        Frame::new()
                            .fill(colors.tile)
                            .stroke(
                                self.library
                                    .category_rank(i)
                                    .map_or(Stroke::new(1.0, colors.line), |rank| {
                                        Stroke::new(2.0, [colors.accent, colors.amber, colors.red][rank])
                                    }),
                            )
                            .inner_margin(if self.library.category_rank(i).is_some() {
                                0
                            } else {
                                1
                            })
                            .corner_radius(8)
                            .show(ui, |ui| {
                                ui.with_layout(Layout::top_down(Align::Min), |ui| {
                                    ui.spacing_mut().item_spacing.y = 0.0;
                                    ui.set_width(width - 4.0);
                                    ui.set_height(height - 4.0);
                                    let (label, _) = ui.allocate_exact_size(
                                        vec2(width - 4.0, 26.0),
                                        Sense::hover(),
                                    );
                                    let heading = format!("{}{}", ["Genres", "Artists", "Albums"][i], if self.library.browse.categories[i].name_filter.is_empty() { String::new() } else { format!(" · {}", self.library.browse.categories[i].name_filter) });
                                    clipped_text_font(ui.painter(), label.shrink2(vec2(8.0, 0.0)), &heading, colors.accent, widgets::bold(13.0), false);
                                    if loading {
                                        for row in 0..((height - 28.0) / ROW_HEIGHT) as usize {
                                            let rect = Rect::from_min_size(
                                                ui.cursor().min
                                                    + vec2(8.0, row as f32 * ROW_HEIGHT),
                                                vec2((width - 20.0).max(0.0), ROW_HEIGHT),
                                            );
                                            placeholder(ui, rect, width * 0.55);
                                        }
                                        return;
                                    }
                                    let selected = self.library.browse.categories[i].selected.clone();
                                    let all = Choice {
                                        id: i64::MIN,
                                        name: ["All genres", "All artists", "All albums"][i].into(),
                                    };
                                    let category = &self.library.browse.categories[i];
                                    let mut count = category.row_count();
                                    if category.total == 0 && (self.library.category_loading(i) || category.failed_pages.contains(&0)) {
                                        count = count.max(((height - 28.0) / ROW_HEIGHT).ceil() as usize);
                                    }
                                    let scroll_id = ("category", i, self.library.profiles().selected);
                                    let mut scroll = egui::ScrollArea::vertical()
                                        .id_salt(scroll_id)
                                        .auto_shrink([false, false])
                                        .max_height(height - 28.0);
                                    if !self.library.category_initial_loading(i) &&
                                        self.library.browse.category_scroll[i].is_some_and(|row| row < category.total) {
                                        let row = self.library.browse.category_scroll[i].take().unwrap_or_default();
                                        let top = (row + category.pinned.len() + 1) as f32 * ROW_HEIGHT;
                                        let offset = egui::scroll_area::State::load(ui.ctx(), ui.make_persistent_id(scroll_id))
                                            .map_or(0.0, |state| state.clamped_offset().y);
                                        if top < offset || top + ROW_HEIGHT > offset + height - 28.0 {
                                            scroll = scroll.animated(false).vertical_scroll_offset((top - ROW_HEIGHT).max(0.0));
                                        }
                                    } else if self.restore_categories {
                                        let index = selected.iter().filter_map(|choice| {
                                            self.library.browse.categories[i].position(choice.id)
                                        }).next().map_or(0, |row| row + 1);
                                        scroll = scroll.vertical_scroll_offset(
                                            index.saturating_sub(1) as f32 * ROW_HEIGHT,
                                        );
                                    }
                                    scroll.show_rows(
                                        ui,
                                        ROW_HEIGHT,
                                        count.saturating_add(1),
                                        |ui, range| {
                                            let result = self.library.category_viewport(
                                                i, range.start.saturating_sub(1)..range.end.saturating_sub(1),
                                            );
                                            self.library.action(result);
                                            for index in range {
                                                let choice = if index == 0 {
                                                    Some(all.clone())
                                                } else {
                                                    self.library.browse.categories[i].choice_at(index - 1).cloned()
                                                };
                                                let Some(choice) = choice else {
                                                    let category = &self.library.browse.categories[i];
                                                    let offset = category.page_offset(index - 1);
                                                    let failed = category.failed_pages.contains(&offset);
                                                    let (rect, response) = ui.allocate_exact_size(
                                                        vec2(width - 4.0, ROW_HEIGHT),
                                                        if failed { Sense::click() } else { Sense::hover() },
                                                    );
                                                    if failed {
                                                        clipped_text(ui.painter(), rect.shrink2(vec2(8.0, 0.0)), "Retry loading", colors.muted, 13.0, false);
                                                        if response.clicked() {
                                                            let result = self.library.retry_category_page(i, offset);
                                                            self.library.action(result);
                                                        }
                                                    } else {
                                                        placeholder(ui, rect.shrink2(vec2(8.0, 0.0)), width * 0.55);
                                                    }
                                                    continue;
                                                };
                                                let label = model::category_label(&choice.name);
                                                let active = if index == 0 {
                                                    selected.is_empty()
                                                } else {
                                                    selected.iter().any(|value| value.id == choice.id)
                                                };
                                                let playing_name = [
                                                    self.library.playing.genre.as_str(),
                                                    self.library.playing.artist.as_str(),
                                                    self.library.playing.album.as_str(),
                                                ][i];
                                                let playing = self.library.playing_in_view()
                                                    && index != 0
                                                    && !playing_name.is_empty()
                                                    && choice
                                                        .name
                                                        .eq_ignore_ascii_case(playing_name);
                                                let (rect, response) = ui.allocate_exact_size(
                                                    vec2(width - 4.0, ROW_HEIGHT),
                                                    Sense::CLICK | Sense::DRAG,
                                                );
                                                response.widget_info(|| {
                                                    egui::WidgetInfo::selected(
                                                        egui::Role::ListBoxOption,
                                                        ui.is_enabled(),
                                                        active,
                                                        label,
                                                    )
                                                });
                                                let (text, _) = row_surface(
                                                    ui,
                                                    rect,
                                                    0,
                                                    active && index != 0,
                                                    playing,
                                                    response.hovered(),
                                                );
                                                clipped_text_font(
                                                    ui.painter(),
                                                    rect.shrink2(vec2(8.0, 0.0)),
                                                    label,
                                                    text,
                                                    row_font(index == 0 || playing),
                                                    false,
                                                );
                                                if response.clicked() || response.drag_started() {
                                                    self.category_focus = Some(i);
                                                    let modifiers = ui.input(|input| input.modifiers);
                                                    if index == 0 {
                                                        self.restore_categories = true;
                                                    }
                                                    if !response.drag_started() || !active {
                                                        changed |= self.library.select_category_with_modifiers(
                                                            i, (index != 0).then(|| choice.clone()), modifiers.shift, modifiers.command || modifiers.ctrl,
                                                        );
                                                    }
                                                }
                                                response.context_menu(|ui| {
                                                    ui.spacing_mut().button_padding.x = MENU_HORIZONTAL_PADDING;
                                                    for (label, action) in [("Play", CategoryAction::Play), ("Play next", CategoryAction::Queue(::musikcore::InsertPosition::PlayNext)), ("Add to queue", CategoryAction::Queue(::musikcore::InsertPosition::Append))] {
                                                        if matches!(action, CategoryAction::Queue(_)) && !self.library.playback_ready() {
                                                            continue;
                                                        }
                                                        if ui.button(label).clicked() {
                                                            if index != 0 && !active { self.library.select_category(i, Some(choice.clone())); changed = true; }
                                                            let result = self.library.category_query().and_then(|query| self.library.run_category(query, action));
                                                            self.library.playback_action(result); ui.close();
                                                        }
                                                    }
                                                });
                                                if response.double_clicked() {
                                                    let query = self.library.category_query();
                                                    let result = query.and_then(|query| self.library.run_category(query, CategoryAction::Play));
                                                    self.library.playback_action(result);
                                                }
                                                if response.drag_started() && let Ok(query) = self.library.category_query() {
                                                    response.dnd_set_drag_payload(DraggedTrack {
                                                        source: self.library.source_revision(),
                                                        source_id: self.library.browse.source.as_ref().map(|source| source.as_raw()),
                                                        playlist_compatible: true,
                                                        revision: self.library.browse.revision,
                                                        page: Page::Library,
                                                        row: 0, rows: Vec::new(),
                                                        category: Some(query),
                                                        title: label.to_owned(),
                                                    });
                                                }
                                            }
                                        },
                                    );
                                });
                            });
                    });
                }
            },
        );
        ui.add_space(3.5);
        let (id, rect) = ui.allocate_space(vec2(ui.available_width(), 3.0));
        let response = ui.interact(rect.expand2(vec2(0.0, 2.0)), id, Sense::drag());
        let response = response.on_hover_cursor(egui::CursorIcon::ResizeVertical);
        let center = rect.center();
        ui.painter().line_segment(
            [center - vec2(15.0, 0.0), center + vec2(15.0, 0.0)],
            Stroke::new(
                1.0,
                if response.hovered() || response.dragged() {
                    colors.muted
                } else {
                    colors.line
                },
            ),
        );
        if response.dragged() {
            self.category_height = (height + response.drag_delta().y)
                .clamp(72.0, (ui.available_height() + height - 150.0).max(72.0));
        }
        ui.add_space(3.5);
        if changed {
            self.search_at = None;
            self.selected.clear();
            self.scroll_to = Some(0);
            let result = self.library.refresh();
            self.library.action(result);
        }
    }
}
