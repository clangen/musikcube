use super::*;
use crate::geometry::Transport;
use ::musikcore::{PlaybackCommand as Command, PlaybackTransportState, RepeatMode, StreamState};

impl Browser {
    pub(super) fn track_summary(&self) -> String {
        let count = self.library.count();
        let mut label = if matches!(
            self.library.index_state,
            ::musikcore::IndexerState::Indexing | ::musikcore::IndexerState::Stopping
        ) {
            format!("Indexing · {} tracks", self.library.index_updates)
        } else if self.library.browse.searching && count == 0 {
            "Loading…".to_owned()
        } else if let Some((seconds, bytes)) = self.library.totals() {
            let mut summary =
                format!("song count: {count}  ·  running time: {}", model::time(seconds));
            if bytes > 0 {
                let mut size = bytes as f64;
                let mut unit = "B";
                for next in ["KB", "MB", "GB", "TB", "PB"] {
                    if size < 1000. {
                        break;
                    }
                    size /= 1000.;
                    unit = next;
                }
                summary.push_str(&format!("  ·  size: {size:.1} {unit}"));
            }
            summary
        } else if count == 1 {
            "1 track".to_owned()
        } else {
            format!("{count} tracks")
        };
        if !self.selected.rows.is_empty() {
            label.push_str(&format!("  ·  {} selected", self.selected.rows.len()));
        }
        label
    }

    pub(super) fn summary_bar(&mut self, ui: &mut Ui) {
        let colors = palette(ui.ctx());
        let now = Instant::now();
        let elapsed = now.duration_since(self.spectrum_at);
        let playing = self.library.playback_state.transport_state
            == ::musikcore::PlaybackTransportState::Playing;
        if elapsed >= SPECTRUM_INTERVAL || self.spectrum.levels.is_empty() {
            let frame = if playing {
                self.library.core().visualizers().spectrum().ok()
            } else {
                None
            };
            self.spectrum.update(
                ui.available_width(),
                frame.as_ref().map(|frame| (&frame.bins, frame.sample_rate_hz)),
                elapsed.as_secs_f32(),
            );
            self.spectrum_at = now;
        }
        let (rect, _) = ui.allocate_exact_size(vec2(ui.available_width(), 26.0), Sense::hover());
        let mut job = egui::text::LayoutJob::simple_singleline(
            self.track_summary(),
            FontId::proportional(13.0),
            colors.text,
        );
        job.wrap = egui::text::TextWrapping::truncate_at_width(rect.width());
        let caption = ui.painter().layout_job(job);
        let bands = self.spectrum.levels.len();
        if bands > 0 {
            const SEGMENTS: usize = 8;
            let scale = ui.ctx().pixels_per_point();
            let snap = |value: f32| (value * scale).round() / scale;
            let width = rect.width() / bands as f32;
            let segment_width = snap((width - 3.0).max(1.0));
            let segment_height = snap(2.0).max(1.0 / scale);
            let pitch = segment_height + snap(1.0).max(1.0 / scale);
            let stack_height = (SEGMENTS - 1) as f32 * pitch + segment_height;
            let baseline = snap(rect.center().y + stack_height / 2.0);
            for (band, level) in self.spectrum.levels.iter().enumerate() {
                let active = (level * SEGMENTS as f32).ceil() as usize;
                let left = snap(rect.left() + band as f32 * width + (width - segment_width) / 2.0);
                // Fade the bands under the caption, leaving full color at the ends.
                let center = left + segment_width / 2.0;
                let distance = (center - rect.center().x).abs() - caption.size().x / 2.0;
                let strength = egui::remap_clamp(distance, 4.0..=36.0, 0.22..=1.0);
                for row in 0..SEGMENTS {
                    let color = match row {
                        7 => colors.red,
                        5..=6 => colors.amber,
                        _ => colors.accent,
                    };
                    let min = pos2(left, baseline - segment_height - row as f32 * pitch);
                    ui.painter().rect_filled(
                        Rect::from_min_size(min, vec2(segment_width, segment_height)),
                        0.0,
                        color.gamma_multiply(if row < active {
                            strength
                        } else {
                            0.13 * strength
                        }),
                    );
                }
            }
        }
        ui.place(rect, egui::Label::new(caption).selectable(false));
        if playing || self.spectrum.levels.iter().any(|v| *v > 0.0) {
            ui.ctx().request_repaint_after(SPECTRUM_INTERVAL);
        }
    }

    pub(super) fn transport(&mut self, ui: &mut Ui) {
        let colors = palette(ui.ctx());
        if !self.library.playback_ready() {
            ui.centered_and_justified(|ui| ui.colored_label(colors.muted, "Playback unavailable"));
            return;
        }
        let state = self.library.playback_state;
        let buffering = matches!(state.stream, StreamState::Buffering | StreamState::Buffered)
            && !matches!(
                state.transport_state,
                PlaybackTransportState::Paused | PlaybackTransportState::Prepared
            );
        let show_track =
            self.library.has_active_track() || (buffering && self.library.playing.id > 0);

        let reveal = ui.ctx().animate_bool_with_time(
            Id::unique("transport-cover"),
            show_track && self.library.artwork.texture.is_some(),
            if self.reduced_motion {
                0.0
            } else {
                0.18
            },
        );
        let layout = Transport::new(
            ui.available_rect_before_wrap(),
            reveal,
            self.appearance.flip_transport_controls,
        );
        self.transport_buttons(ui, &layout);
        self.volume_slider(ui, layout.volume);
        self.seek_slider(ui, layout.seek);
        self.cover_art(ui, layout.artwork, show_track);
        if show_track {
            self.track_details(ui, layout.metadata, buffering);
        } else {
            let label = if state.stream == StreamState::OpenFailed {
                "Playback failed"
            } else if buffering || state.transport_state == PlaybackTransportState::Playing {
                "Loading…"
            } else {
                "nothing playing"
            };
            clipped_text(ui.painter(), layout.metadata, label, colors.muted, 13.0, false);
        }
    }

    fn cover_art(&mut self, ui: &mut Ui, rect: Rect, show_track: bool) {
        let texture = self.library.artwork.texture.as_ref().filter(|_| show_track);
        let id = texture.map(|image| image.id());
        if self.artwork_texture != id {
            self.artwork_texture = id;
            self.artwork_appeared = Instant::now();
        }
        if let Some(artwork) = texture {
            let fade = if self.reduced_motion {
                1.0
            } else {
                (self.artwork_appeared.elapsed().as_secs_f32() / 0.18).min(1.0)
            };
            let size = egui::Vec2::splat(rect.height());
            // Reveal the full-size cover without stretching it as the slot opens.
            ui.scope_builder(UiBuilder::new().max_rect(rect), |ui| {
                ui.shrink_clip_rect(rect);
                egui::Image::new(artwork)
                    .corner_radius(4)
                    .tint(Color32::WHITE.gamma_multiply(fade))
                    .paint_at(ui, Rect::from_min_size(rect.min, size));
            });
            if fade < 1.0 {
                ui.ctx().request_repaint();
            }
        }
    }

    fn track_details(&self, ui: &Ui, rect: Rect, loading: bool) {
        let colors = palette(ui.ctx());
        let now = &self.library.playing;
        let title = if loading {
            "loading"
        } else {
            "now playing"
        };
        let mut song = egui::text::LayoutJob::default();
        let mut credits = egui::text::LayoutJob::default();
        let append = |job: &mut egui::text::LayoutJob, label: &str, value: &str| {
            if !job.text.is_empty() {
                job.append("  ", 0.0, egui::TextFormat::default());
            }
            job.append(
                label,
                0.0,
                egui::TextFormat::simple(FontId::proportional(13.0), colors.muted),
            );
            if !value.is_empty() {
                job.append(
                    &format!(" {value}"),
                    0.0,
                    egui::TextFormat::simple(widgets::bold(13.0), colors.text),
                );
            }
        };
        append(&mut song, title, &now.title);
        if !now.artist.is_empty() {
            append(&mut credits, "by", &now.artist);
        }
        if !now.album.is_empty() {
            append(&mut credits, "from the album", &now.album);
        }
        let draw = |mut job: egui::text::LayoutJob, center: f32| {
            job.wrap.max_width = rect.width();
            job.wrap.max_rows = 1;
            job.wrap.break_anywhere = true;
            let galley = ui.painter().layout_job(job);
            let origin = pos2(rect.left(), center - galley.size().y / 2.0);
            ui.painter().with_clip_rect(rect).galley(origin, galley, colors.text);
        };
        let tooltip = if credits.text.is_empty() {
            song.text.clone()
        } else {
            format!("{}\n{}", song.text, credits.text)
        };
        if credits.text.is_empty() {
            draw(song, rect.center().y);
        } else {
            draw(song, rect.top() + rect.height() * 0.25);
            draw(credits, rect.top() + rect.height() * 0.75);
        }
        ui.interact(rect, Id::unique("now-playing-details"), Sense::hover()).on_hover_text(tooltip);
    }

    fn transport_buttons(&mut self, ui: &mut Ui, layout: &Transport) {
        let state = self.library.playback_state;
        let playing = state.transport_state == PlaybackTransportState::Playing;
        let mut button = |row, column, icon, label: &str, active| {
            let rect = layout.button(row, column);
            ui.scope_builder(UiBuilder::new().max_rect(rect), |ui| {
                icon_button_size(ui, icon, label, active, rect.size()).clicked()
            })
            .inner
        };
        if button(
            0,
            0,
            Icon::Shuffle,
            if state.shuffled {
                "Shuffle on"
            } else {
                "Shuffle off"
            },
            state.shuffled,
        ) {
            self.control(Command::ToggleShuffle);
        }
        let (repeat_icon, repeat_label) = match state.repeat {
            RepeatMode::Track => (Icon::RepeatOne, "Repeat track"),
            RepeatMode::List => (Icon::Repeat, "Repeat queue"),
            _ => (Icon::Repeat, "Repeat off"),
        };
        if button(0, 1, repeat_icon, repeat_label, state.repeat != RepeatMode::Off) {
            self.control(Command::ToggleRepeat);
        }
        let (mute_icon, mute_label) = if state.muted {
            (Icon::Muted, "Unmute")
        } else {
            (Icon::Volume, "Mute")
        };
        if button(0, 2, mute_icon, mute_label, state.muted) {
            self.control(Command::ToggleMute);
        }
        if button(0, 3, Icon::Monitor, "Visualizers", self.visualizer_active) {
            let result = self.click_visualizer();
            self.library.action(result);
        }
        if button(1, 0, Icon::Previous, "Previous track", false) {
            self.control(Command::Previous);
        }
        let (play_icon, play_label) = if playing {
            (Icon::Pause, "Pause")
        } else {
            (Icon::Play, "Play")
        };
        let stopped = state.transport_state == PlaybackTransportState::Stopped;
        if button(1, 1, play_icon, play_label, !stopped) {
            if !stopped {
                self.control(Command::TogglePause);
            } else if self.library.ready(self.library.profiles().selected)
                && let Some(&first) = self.library.ids().first()
            {
                let result = self.library.play(0, first);
                self.library.playback_action(result);
            }
        }
        if button(1, 2, Icon::Stop, "Stop", false) {
            self.control(Command::Stop);
        }
        if button(1, 3, Icon::Next, "Next track", false) {
            self.control(Command::Next);
        }
    }

    fn control(&mut self, command: Command) {
        let result = self.playback.borrow_mut().control(command).map_err(|e| e.to_string());
        self.library.playback_action(result);
    }

    fn click_visualizer(&mut self) -> Result<()> {
        let mut visualizers = self.library.core().visualizers();
        let names = visualizers.list().map_err(|e| e.to_string())?;
        if names.len() != 1 {
            self.dialogs.visualizers(names);
            return Ok(());
        }

        /* the native window can close independently between repaints. */
        let visible = visualizers.is_visible().map_err(|e| e.to_string())?;
        if visible {
            if let Err(error) = visualizers.hide()
                && error.kind != ::musikcore::ErrorKind::NotFound
            {
                return Err(error.to_string());
            }
        } else {
            visualizers.show(0).map_err(|e| e.to_string())?;
        }
        self.visualizer_active = !visible;
        Ok(())
    }

    fn volume_slider(&mut self, ui: &mut Ui, rect: Rect) {
        let colors = palette(ui.ctx());
        let label = rect.with_max_x(rect.left() + 24.0);
        let percent = rect.with_min_x(rect.right() - 36.0);
        let rail = rect.with_min_x(label.right()).with_max_x(percent.left());
        clipped_text(ui.painter(), label, "vol:", colors.muted, 12.0, true);
        let mut value = self.library.playback_state.volume;
        ui.scope_builder(UiBuilder::new().max_rect(rail), |ui| {
            if widgets::slider(ui, rail.width(), &mut value, 1.0, true, "Volume").changed() {
                match ::musikcore::Volume::new(value) {
                    Ok(volume) => self.control(Command::SetVolume(volume)),
                    Err(error) => self.library.playback_action(Err(error.to_string())),
                }
            }
        });
        clipped_text(
            ui.painter(),
            percent,
            &format!("{:.0}%", value * 100.0),
            colors.text,
            12.0,
            true,
        );
    }

    fn seek_slider(&mut self, ui: &mut Ui, rect: Rect) {
        let colors = palette(ui.ctx());
        let state = self.library.playback_state;
        let duration = state.duration.unwrap_or(0.0);
        let label_width = if duration.max(state.position) >= 3600.0 {
            54.0
        } else {
            36.0
        };
        let elapsed = rect.with_max_x(rect.left() + label_width);
        let total = rect.with_min_x(rect.right() - label_width);
        let rail = rect.with_min_x(elapsed.right()).with_max_x(total.left());
        let mut position = state.position;
        ui.scope_builder(UiBuilder::new().max_rect(rail), |ui| {
            if widgets::slider(
                ui,
                rail.width(),
                &mut position,
                duration.max(1.0),
                duration > 0.0,
                "Playback position",
            )
            .changed()
            {
                match Duration::try_from_secs_f64(position) {
                    Ok(time) => self.control(Command::SeekTo(time)),
                    Err(error) => self.library.playback_action(Err(error.to_string())),
                }
            }
        });
        clipped_text(ui.painter(), elapsed, &model::time(position), colors.muted, 12.0, false);
        clipped_text(ui.painter(), total, &model::time(duration), colors.muted, 12.0, true);
    }
}
