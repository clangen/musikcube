use eframe::egui;

pub fn window_icon() -> egui::IconData {
    /* AppKit's icon_256x256.png already includes the Dock margin. embed a
    copy so other platforms can build without AppKit. */
    eframe::icon_data::from_png_bytes(include_bytes!("../assets/musikcube.png"))
        .expect("the embedded musikcube icon must be a valid PNG")
}

#[cfg(test)]
mod tests {
    use super::*;
    use eframe::icon_data::IconDataExt;

    #[test]
    fn window_icon_keeps_the_crt_margin() {
        let icon = window_icon().to_image().unwrap();
        assert_eq!(icon.dimensions(), (256, 256));
        assert_eq!(icon.get_pixel(24, 128)[3], 0);
        assert_eq!(icon.get_pixel(25, 128)[3], 255);
    }

    #[test]
    fn scanlines_survive_dock_scaling() {
        use image::imageops::{FilterType, resize};

        let icon = window_icon().to_image().unwrap();
        let dock = resize(&icon, 76, 76, FilterType::Triangle);
        /* sample the green channel along the first note stem at 38 points on Retina. */
        let green = |y| dock.get_pixel(39, y)[1];
        let edges = (30..45).filter(|&y| green(y).abs_diff(green(y + 1)) > 40).count();
        assert!(edges >= 5, "expected visible scanlines, found {edges} edges");
    }
}
