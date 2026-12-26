/* pure state tests protect ordering and timing without a running audio engine. */
use crate::{model::*, profiles::Server};
use std::time::{Duration, Instant};

#[test]
fn category_label_displays_blank_without_changing_its_value() {
    let blank = Choice {
        id: 0,
        name: "  ".into(),
    };
    assert_eq!(category_label(&blank.name), "(Unknown)");
    assert_eq!(blank.name, "  ");
    assert_eq!(category_label(""), "(Unknown)");
    assert_eq!(category_label("  Artist  "), "  Artist  ");
}

#[test]
fn category_retains_the_active_filter_when_search_has_no_matches() {
    /* an empty query result must not silently clear the user's filter. */
    let selected = Choice {
        id: 7,
        name: "Ambient".into(),
    };
    let mut category = Category {
        selected: vec![selected.clone()],
        ..Default::default()
    };
    category.replace(vec![]);
    assert_eq!(category.choice_at(0), Some(&selected));
    category.replace(vec![selected]);
    assert_eq!(category.choices.len(), 1);
}

#[test]
fn category_pages_preserve_selection_and_detect_shifted_results() {
    let selected = Choice {
        id: 3,
        name: "Third".into(),
    };
    let first = Choice {
        id: 1,
        name: "First".into(),
    };
    let second = Choice {
        id: 2,
        name: "Second".into(),
    };
    let mut category = Category {
        selected: vec![selected.clone()],
        ..Default::default()
    };
    assert_eq!(
        category.apply_page(0, 3, vec![first.clone(), second.clone()]),
        CategoryPageUpdate::Applied
    );
    assert_eq!(category.row_count(), 4);
    assert_eq!(category.choice_at(0), Some(&selected));
    assert_eq!(category.choice_at(1), Some(&first));
    assert_eq!(category.choice_at(2), Some(&second));
    assert!(category.choice_at(3).is_none());
    assert_eq!(category.apply_page(2, 3, vec![selected.clone()]), CategoryPageUpdate::Applied);
    assert_eq!(
        category.choices.values().cloned().collect::<Vec<_>>(),
        vec![first.clone(), second.clone(), selected]
    );
    assert_eq!(category.row_count(), 3);
    assert_eq!(category.apply_page(3, 4, vec![first]), CategoryPageUpdate::Changed);
    assert_eq!(category.apply_page(0, 1, vec![]), CategoryPageUpdate::Empty);
    assert!(category.failed_pages.contains(&0));
}
#[test]
fn category_pages_load_large_results_and_unpin_late_selection() {
    let choices: Vec<_> = (0..251)
        .map(|id| Choice {
            id,
            name: format!("Category {id}"),
        })
        .collect();
    let mut category = Category {
        selected: vec![choices[220].clone()],
        ..Default::default()
    };
    assert_eq!(category.apply_page(0, 251, choices[..100].to_vec()), CategoryPageUpdate::Applied);
    assert_eq!(category.choice_at(0), Some(&choices[220]));
    assert_eq!(
        category.apply_page(100, 251, choices[100..200].to_vec()),
        CategoryPageUpdate::Applied
    );
    assert_eq!(category.apply_page(200, 251, choices[200..].to_vec()), CategoryPageUpdate::Applied);
    assert_eq!(category.choices.values().cloned().collect::<Vec<_>>(), choices);
    assert_eq!(category.row_count(), 251);
    assert_eq!(category.selected, vec![choices[220].clone()]);
}
#[test]
fn category_can_load_the_visible_page_without_loading_every_preceding_page() {
    let mut category = Category::default();
    let page = |start| {
        (start..start + 100)
            .map(|id| Choice {
                id,
                name: format!("Artist {id:04}"),
            })
            .collect()
    };
    assert_eq!(category.apply_page(0, 1000, page(0)), CategoryPageUpdate::Applied);
    assert_eq!(
        category.apply_page(900, 1000, page(900)),
        CategoryPageUpdate::Applied,
        "jumping to the bottom must not require fetching the intervening pages",
    );
    assert_eq!(category.total, 1000);
    assert_eq!(category.row_count(), 1000);
    assert_eq!(category.choices.len(), 200, "unloaded rows must not allocate metadata");
    assert_eq!(category.choice_at(900).unwrap().id, 900);
    assert!(category.choice_at(500).is_none());
    assert_eq!(category.missing_pages(450..460), vec![400]);
    assert!(category.missing_pages(900..910).is_empty());
    assert_eq!(category.apply_page(400, 1000, page(400)), CategoryPageUpdate::Applied);
    assert_eq!(category.row_count(), 1000, "loading a page must not change scrollbar extent");
    assert_eq!(category.choice_at(450).unwrap().id, 450);
    assert_eq!(category.choice_at(900).unwrap().id, 900);
}

#[test]
fn category_failed_pages_preserve_loaded_rows_and_can_be_retried_independently() {
    let mut category = Category::default();
    let first = Choice {
        id: 1,
        name: "First".into(),
    };
    category.apply_page(0, 1000, vec![first.clone()]);
    assert_eq!(category.apply_page(900, 1000, vec![]), CategoryPageUpdate::Empty);
    assert_eq!(category.row_count(), 1000);
    assert_eq!(category.choice_at(0), Some(&first));
    assert!(category.missing_pages(900..910).is_empty());
    assert!(!category.missing_pages(500..510).is_empty());
    category.failed_pages.remove(&900);
    assert_eq!(category.missing_pages(900..910), vec![900]);
}

#[test]
fn category_range_selection_cannot_silently_skip_unloaded_ids() {
    let first = Choice {
        id: 1,
        name: "First".into(),
    };
    let last = Choice {
        id: 1000,
        name: "Last".into(),
    };
    let mut category = Category::default();
    category.apply_page(0, 1000, vec![first.clone()]);
    category.apply_page(999, 1000, vec![last.clone()]);
    assert!(category.select(first.clone(), false, false));
    assert!(!category.select(last.clone(), true, false));
    assert_eq!(category.selected, vec![first]);
    assert!(category.select(last, false, true));
    assert_eq!(category.keys(), vec![1, 1000]);
}

#[test]
fn category_intersections_preserve_search_order_and_duplicate_positions() {
    /* category order cannot replace the selected sort or collapse duplicates. */
    assert_eq!(intersect(vec![4, 2, 4, 3, 1], &[vec![2, 4, 3], vec![4, 2]], false), vec![4, 2, 4]);
    assert_eq!(intersect(vec![4, 2, 3, 1], &[vec![2, 4]], true), vec![2, 4]);
    assert!(intersect(vec![1, 2], &[vec![]], false).is_empty());
}
#[test]
fn playlist_moves_target_a_position_even_when_ids_repeat() {
    /* moving the second occurrence must leave the first occurrence untouched. */
    let mut rows = vec![(7, "first"), (3, "middle"), (7, "second")];
    assert!(move_row(&mut rows, 2, 1));
    assert_eq!(rows, vec![(7, "first"), (7, "second"), (3, "middle")]);
    assert!(!move_row(&mut rows, 4, 1));
    assert_eq!(insertion_position(0, 2, true), 2);
    assert_eq!(insertion_position(2, 0, false), 0);
    assert_eq!(insertion_position(1, 1, true), 1);
}
#[test]
fn remote_paging_waits_for_scroll_to_settle_but_local_reads_do_not() {
    /* time is injected so the test has no wall-clock sleeps or scheduler races. */
    let now = Instant::now();
    let mut viewport = Viewport::default();
    viewport.update(0..20, now);
    assert_eq!(viewport.remaining(true, now), REMOTE_SETTLE);
    assert_eq!(viewport.remaining(false, now), Duration::ZERO);
    viewport.update(0..20, now + Duration::from_millis(200));
    assert_eq!(viewport.remaining(true, now + Duration::from_millis(350)), Duration::ZERO);
    viewport.update(1..21, now + Duration::from_millis(350));
    assert_eq!(
        viewport.remaining(true, now + Duration::from_millis(400)),
        Duration::from_millis(300)
    );
}
#[test]
fn spectrum_attacks_immediately_and_decays_to_idle_after_stop() {
    /* no stale peak may keep the app's repaint timer alive indefinitely. */
    let mut spectrum = Spectrum::default();
    let bins = [80.0; 256];
    assert!(spectrum.update(768.0, Some((&bins, 48000)), 0.045));
    assert_eq!(spectrum.levels.len(), 64);
    assert!(spectrum.levels.iter().all(|v| *v > 0.9));
    assert!(spectrum.update(768.0, None, 0.045));
    assert!(!spectrum.update(768.0, None, 2.0));
    assert!(spectrum.levels.iter().all(|v| *v == 0.0));
}
#[test]
fn spectrum_handles_small_windows_unusual_rates_and_invalid_bins() {
    /* changing geometry or receiving an unusable FFT cannot panic the renderer. */
    let mut spectrum = Spectrum::default();
    let bins = [f32::NAN; 256];
    for rate in [0, 8000, 44100, 192000, 384000] {
        assert!(!spectrum.update(10.0, Some((&bins, rate)), 0.045));
        assert_eq!(spectrum.levels.len(), 8);
        spectrum.update(4000.0, Some((&[80.0; 256], rate)), 0.045);
        assert!(spectrum.levels.iter().all(|v| v.is_finite()));
        spectrum.update(4000.0, None, 2.0);
    }
}
#[test]
fn saved_connections_round_trip_plaintext_and_read_legacy_settings() {
    let server = Server {
        host: "music.example.net".into(),
        password: "fixture\r\npassword\n".into(),
        tls: true,
        allow_untrusted: true,
        ..Default::default()
    };
    let encoded = server.encode();
    assert!(encoded.ends_with(&server.password));
    let decoded = Server::decode(&encoded).unwrap();
    assert_eq!(decoded.password, server.password);
    let legacy = Server::decode(
        "musikcube-server-v1\r\nmusic.example.net\r\n7905\r\n7906\r\ntrue\r\ntrue\r\n",
    )
    .unwrap();
    assert!(legacy.password.is_empty());
    assert_eq!(legacy.identity(), server.identity());
    assert_eq!(decoded.identity(), server.identity());
    assert!(decoded.allow_untrusted);
    assert!(Server::decode("invalid").is_err());
    let invalid = Server {
        host: "one\ntwo".into(),
        ..server
    };
    assert!(invalid.validate().is_err());
}
#[test]
fn duration_formatting_handles_long_tracks_and_invalid_input() {
    /* duration labels must not wrap at one hour or display negative seeks. */
    assert_eq!(time(3661.0), "1:01:01");
    assert_eq!(time(65.9), "1:05");
    assert_eq!(time(-1.0), "0:00");
    assert_eq!(time(f64::INFINITY), "0:00");
}

#[test]
fn artwork_cache_survives_restart_and_recovers_from_corrupt_files() {
    /* a second cache instance represents an app restart; an invalid image must
    become a cache miss so the adapter can fetch it again from the source. */
    let root = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("../../../build/cache-tests")
        .join(format!(
            "{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
    let ui = eframe::egui::Context::default();
    let cache = crate::artwork::Cache::at(root.clone());
    let mut bytes = std::io::Cursor::new(Vec::new());
    image::RgbaImage::from_pixel(2, 2, image::Rgba([184, 187, 38, 255]))
        .write_to(&mut bytes, image::ImageFormat::Png)
        .unwrap();
    cache.store("remote:a:7905:album7", 1, 7, bytes.into_inner(), &ui);
    /* workers wake the UI; this bounded helper waits without a fixed delay. */
    fn ready(cache: &crate::artwork::Cache) -> crate::artwork::Ready {
        let deadline = Instant::now() + Duration::from_secs(3);
        loop {
            if let Some(ready) = cache.poll() {
                return ready;
            }
            assert!(Instant::now() < deadline, "artwork worker timed out");
            std::thread::sleep(Duration::from_millis(2));
        }
    }
    let stored = ready(&cache);
    assert!(stored.image.is_some());
    assert!(!stored.cached);
    let restarted = crate::artwork::Cache::at(root.clone());
    restarted.read("remote:a:7905:album7", 2, 7, &ui);
    let hit = ready(&restarted);
    assert!(hit.cached && hit.image.is_some());
    assert_eq!(hit.epoch, 2);
    assert_ne!(
        crate::artwork::cache_key("remote:a:7905:album7"),
        crate::artwork::cache_key("remote:b:7905:album7")
    );
    restarted.read("remote:b:7905:album7", 3, 7, &ui);
    assert!(ready(&restarted).image.is_none());
    let file = root.join(format!("{}.image", crate::artwork::cache_key("remote:a:7905:album7")));
    std::fs::write(&file, b"not an image").unwrap();
    restarted.read("remote:a:7905:album7", 4, 7, &ui);
    assert!(ready(&restarted).image.is_none());
    assert!(!file.exists());
    std::fs::remove_dir_all(root).unwrap();
}

#[test]
fn transport_separates_controls_metadata_and_sliders_during_cover_reveal() {
    use crate::geometry::{TRANSPORT_HEIGHT, Transport};
    use eframe::egui::{Rect, pos2, vec2};
    for width in [400.0, 640.0, 800.0, 1000.0, 1222.0, 1600.0] {
        let bounds = Rect::from_min_size(pos2(0.0, 10.0), vec2(width, TRANSPORT_HEIGHT));
        for flipped in [false, true] {
            let empty = Transport::new(bounds, 0.0, flipped);
            for reveal in [0.0, 0.5, 1.0] {
                let layout = Transport::new(bounds, reveal, flipped);
                for rect in
                    [layout.buttons, layout.artwork, layout.metadata, layout.volume, layout.seek]
                {
                    assert!(bounds.contains_rect(rect));
                    assert!(!rect.is_negative());
                }
                assert_eq!(layout.buttons, empty.buttons);
                assert!((empty.seek.width() - layout.seek.width() - 60.0 * reveal).abs() < 0.001);
                if !flipped {
                    assert!(layout.buttons.right() < layout.artwork.left());
                } else {
                    assert!(layout.volume.right() < layout.buttons.left());
                    assert!(layout.seek.right() < layout.buttons.left());
                }
                assert!(layout.artwork.right() <= layout.metadata.left());
                assert!(layout.metadata.right() < layout.volume.left());
                assert!(layout.metadata.bottom() <= layout.seek.top());
                assert!(layout.volume.bottom() <= layout.seek.top());
                assert_eq!(layout.seek.left(), layout.metadata.left());
                assert_eq!(layout.seek.right(), layout.volume.right());
                assert!(layout.seek.width() >= 140.0);
                for column in 0..4 {
                    let upper = layout.button(0, column);
                    let lower = layout.button(1, column);
                    assert_eq!(upper.left(), lower.left());
                    assert_eq!(upper.size(), lower.size());
                    assert!(upper.bottom() < lower.top());
                    if column > 0 {
                        assert!(layout.button(0, column - 1).right() < upper.left());
                    }
                }
            }
        }
    }
}

#[test]
fn header_search_and_clear_share_the_vertical_center() {
    /* text and its clear button must remain centered when search becomes active. */
    use eframe::egui::{Rect, pos2, vec2};
    let bounds = Rect::from_min_size(pos2(238.0, 12.0), vec2(226.0, 26.0));
    for populated in [false, true] {
        let layout = crate::geometry::SearchField::new(bounds, populated);
        assert_eq!(layout.search.center().y, bounds.center().y);
        assert_eq!(layout.input.center().y, bounds.center().y);
        assert_eq!(layout.clear.center().y, bounds.center().y);
        assert_eq!(layout.search.right(), bounds.right());
        assert!(layout.search.contains_rect(layout.clear));
        assert!(layout.search.contains_rect(layout.input));
        if populated {
            assert!(layout.input.right() <= layout.clear.left());
        }
    }
}

#[test]
fn spectrum_boundaries_follow_geometry_and_sample_rate_changes() {
    /* sparse energy exposes stale frequency boundaries after resize or format
    changes, including geometry changes while the meter is paused. */
    let mut spectrum = Spectrum::default();
    let mut bins = [0.0; 256];
    for bin in [2, 9, 31, 74, 157] {
        bins[bin] = 80.0;
    }
    for (width, rate) in
        [(768.0, 48000), (360.0, 48000), (360.0, 44100), (768.0, 44100), (768.0, 44100)]
    {
        spectrum.update(width, Some((&bins, rate)), 2.0);
        let mut fresh = Spectrum::default();
        fresh.update(width, Some((&bins, rate)), 2.0);
        assert_eq!(spectrum.levels, fresh.levels);
        spectrum.update(120.0, None, 2.0);
    }
}

#[test]
fn spectrum_decay_preserves_elapsed_time_at_the_lower_refresh_rate() {
    /* lowering repaint frequency must not lengthen the meter's release tail. */
    let decay = |interval: Duration| {
        let mut spectrum = Spectrum::default();
        spectrum.update(768.0, Some((&[80.0; 256], 48000)), 0.0);
        let mut remaining = Duration::from_millis(900);
        while !remaining.is_zero() {
            let step = interval.min(remaining);
            spectrum.update(768.0, None, step.as_secs_f32());
            remaining -= step;
        }
        spectrum.levels
    };
    let original = decay(Duration::from_millis(45));
    let reduced = decay(SPECTRUM_INTERVAL);
    for (original, reduced) in original.iter().zip(reduced) {
        assert!((original - reduced).abs() < 0.00001);
        assert!(reduced > 0.0 && reduced < 0.2);
    }
}

#[test]
fn range_selection_toggles_and_keeps_a_stable_anchor() {
    let mut selection = RowSelection::default();
    selection.select(2, false, false);
    selection.select(5, true, false);
    assert_eq!(selection.rows.iter().copied().collect::<Vec<_>>(), vec![2, 3, 4, 5]);
    selection.select(3, true, false);
    assert_eq!(selection.rows.iter().copied().collect::<Vec<_>>(), vec![2, 3]);
    selection.select(7, false, true);
    selection.select(2, false, true);
    assert_eq!(selection.rows.iter().copied().collect::<Vec<_>>(), vec![3, 7]);
    selection.all(3);
    assert_eq!(selection.rows.iter().copied().collect::<Vec<_>>(), vec![0, 1, 2]);
}

#[test]
fn moving_nonadjacent_duplicate_entries_preserves_order() {
    let mut ids = vec![7, 2, 7, 4, 5];
    assert_eq!(move_rows(&mut ids, &[0, 2], 5), Some(vec![3, 4]));
    assert_eq!(ids, vec![2, 4, 5, 7, 7]);
    let before = ids.clone();
    assert!(move_rows(&mut ids, &[3, 3], 0).is_none());
    assert_eq!(ids, before);
}
