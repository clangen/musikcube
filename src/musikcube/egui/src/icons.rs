use eframe::egui::{self, Color32, Painter, Pos2, Rect, emath::GuiRounding, pos2, vec2};

// Use the same multi-resolution Fluent artwork as WTL and AppKit. Embed it
// so egui works without a theme directory on every supported platform.
macro_rules! fluent {
    ($name:literal) => {
        include_bytes!(concat!("../../shared/themes/gruvbox/icons/", $name, ".ico"))
    };
}

#[derive(Clone, Copy, Hash, Debug)]
pub enum Icon {
    Playlist,
    Folder,
    Disc,
    SmartPlaylist,
    Note,
    Search,
    Settings,
    Equalizer,
    Monitor,
    Shuffle,
    Repeat,
    RepeatOne,
    Muted,
    Queue,
    Desktop,
    Live,
    Server,
    Play,
    Pause,
    Stop,
    Previous,
    Next,
    Volume,
}

impl Icon {
    fn bytes(self) -> &'static [u8] {
        match self {
            Self::Playlist => fluent!("view-media-playlist"),
            Self::Folder => fluent!("folder"),
            Self::Disc => fluent!("media-optical-audio"),
            Self::SmartPlaylist => fluent!("lightbulb"),
            Self::Note => fluent!("view-media-track"),
            Self::Search => fluent!("edit-find"),
            Self::Settings => fluent!("configure"),
            Self::Equalizer => fluent!("equalizer"),
            Self::Monitor => fluent!("view-media-visualization"),
            Self::Shuffle => fluent!("media-playlist-shuffle"),
            Self::Repeat => fluent!("media-playlist-repeat"),
            Self::RepeatOne => fluent!("media-playlist-repeat-song"),
            Self::Muted => fluent!("audio-volume-muted"),
            Self::Queue => fluent!("view-media-queue"),
            Self::Desktop => fluent!("computer"),
            Self::Live => fluent!("network-live"),
            Self::Server => fluent!("network-server"),
            Self::Play => fluent!("media-playback-start"),
            Self::Pause => fluent!("media-playback-pause"),
            Self::Stop => fluent!("media-playback-stop"),
            Self::Previous => fluent!("media-skip-backward"),
            Self::Next => fluent!("media-skip-forward"),
            Self::Volume => fluent!("audio-volume-high"),
        }
    }

    // The project's ICO files contain square PNGs. Prefer the exact pixel
    // size for the display scale, then downsample the next larger frame.
    fn frame(self, pixels: u32) -> (u8, &'static [u8]) {
        let ico = self.bytes();
        let count = u16::from_le_bytes([ico[4], ico[5]]) as usize;
        let entries = ico[6..].as_chunks::<16>().0.iter().take(count);
        let entry = entries
            .min_by_key(|entry| {
                let width = u32::from(entry[0]);
                (width < pixels, width.abs_diff(pixels))
            })
            .expect("embedded icon has no images");
        let size = u32::from_le_bytes(entry[8..12].try_into().unwrap()) as usize;
        let offset = u32::from_le_bytes(entry[12..16].try_into().unwrap()) as usize;
        (entry[0], &ico[offset..offset + size])
    }
}

pub fn glyph(painter: &Painter, center: Pos2, icon: Icon, color: Color32, size: f32) {
    let ctx = painter.ctx();
    let scale = ctx.pixels_per_point();
    let pixels = (size * scale).round().max(1.0) as u32;
    let (resolution, frame) = icon.frame(pixels);
    let key = egui::Id::unique(("fluent", icon, resolution));
    let cached = ctx.data(|data| data.get_temp::<egui::TextureHandle>(key));
    let texture = cached.unwrap_or_else(|| {
        // Preserve the original antialiasing and apply the widget foreground
        // at paint time, sharing one texture across button states.
        let mut image = image::load_from_memory_with_format(frame, image::ImageFormat::Png)
            .expect("embedded Fluent PNG")
            .into_rgba8();
        for pixel in image.pixels_mut() {
            pixel.0[..3].fill(255);
        }
        let dimensions = [image.width() as usize, image.height() as usize];
        let texture = ctx.load_texture(
            format!("fluent-{icon:?}"),
            egui::ColorImage::from_rgba_unmultiplied(dimensions, &image),
            egui::TextureOptions::LINEAR,
        );
        ctx.data_mut(|data| data.insert_temp(key, texture.clone()));
        texture
    });
    let extent = vec2(1.0, 1.0) * (pixels as f32 / scale);
    let rect = Rect::from_min_size((center - extent * 0.5).round_to_pixels(scale), extent);
    painter.image(texture.id(), rect, Rect::from_min_max(Pos2::ZERO, pos2(1.0, 1.0)), color);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fluent_frames_follow_display_scale() {
        for (pixels, expected) in [(16, 16), (20, 20), (23, 24), (32, 32), (80, 64)] {
            let (size, frame) = Icon::Settings.frame(pixels);
            assert_eq!(size, expected);
            let image = image::load_from_memory(frame).unwrap();
            assert_eq!(image.width(), u32::from(size));
            assert_eq!(image.height(), u32::from(size));
        }
    }
}
