/* encoded artwork is cached per source and album identity. filesystem access and
image decoding run on workers; only texture upload and SDK submission use the UI. */
use eframe::egui;
use std::{
    path::{Path, PathBuf},
    sync::mpsc,
};
const MAX_IMAGE_BYTES: u64 = 16 * 1024 * 1024;
const CACHE_BUDGET: u64 = 256 * 1024 * 1024;
pub struct Ready {
    pub epoch: u64,
    pub cover: i64,
    pub image: Option<egui::ColorImage>,
    pub cached: bool,
}
pub struct Cache {
    root: PathBuf,
    tx: mpsc::Sender<Ready>,
    rx: mpsc::Receiver<Ready>,
}
impl Default for Cache {
    fn default() -> Self {
        Self::new()
    }
}
impl Cache {
    pub fn new() -> Self {
        let root = if let Some(path) = std::env::var_os("MUSIKCUBE_GUI_CONFIG") {
            PathBuf::from(path).join("artwork")
        } else if let Some(path) = std::env::var_os("XDG_CACHE_HOME") {
            PathBuf::from(path).join("musikcube-egui/artwork")
        } else if let Some(path) = std::env::var_os("XDG_CONFIG_HOME") {
            PathBuf::from(path).join("musikcube-egui/cache/artwork")
        } else {
            let home = PathBuf::from(std::env::var_os("HOME").unwrap_or_default());
            #[cfg(target_os = "macos")]
            {
                home.join("Library/Caches/musikcube-egui/artwork")
            }
            #[cfg(not(target_os = "macos"))]
            {
                home.join(".cache/musikcube-egui/artwork")
            }
        };
        Self::at(root)
    }
    pub fn at(root: PathBuf) -> Self {
        let (tx, rx) = mpsc::channel();
        Self {
            root,
            tx,
            rx,
        }
    }
    pub fn poll(&self) -> Option<Ready> {
        self.rx.try_recv().ok()
    }
    pub fn read(&self, key: &str, epoch: u64, cover: i64, ctx: &egui::Context) {
        let path = self.root.join(format!("{}.image", cache_key(key)));
        let tx = self.tx.clone();
        let ui = ctx.clone();
        std::thread::spawn(move || {
            let image = std::fs::metadata(&path)
                .ok()
                .filter(|m| m.len() <= MAX_IMAGE_BYTES)
                .and_then(|_| std::fs::read(&path).ok())
                .and_then(|bytes| decode(&bytes));
            if image.is_none() {
                let _ = std::fs::remove_file(&path);
            }
            let _ = tx.send(Ready {
                epoch,
                cover,
                image,
                cached: true,
            });
            ui.request_repaint();
        });
    }
    pub fn store(&self, key: &str, epoch: u64, cover: i64, bytes: Vec<u8>, ctx: &egui::Context) {
        let persist = !key.starts_with("uncached:");
        let root = self.root.clone();
        let path = root.join(format!("{}.image", cache_key(key)));
        let tx = self.tx.clone();
        let ui = ctx.clone();
        std::thread::spawn(move || {
            let image = decode(&bytes);
            if persist && image.is_some() && std::fs::create_dir_all(&root).is_ok() {
                /* a partial write must never replace a usable cached image. */
                let temporary = path.with_extension(format!("{}-{epoch}.tmp", std::process::id()));
                if std::fs::write(&temporary, &bytes).is_ok() {
                    let _ = std::fs::rename(&temporary, &path);
                }
                let _ = std::fs::remove_file(temporary);
                prune(&root);
            }
            let _ = tx.send(Ready {
                epoch,
                cover,
                image,
                cached: false,
            });
            ui.request_repaint();
        });
    }
}
/* stable 128-bit FNV keys avoid filesystem-invalid names and source collisions;
length-prefixed identity components are assembled by the caller. */
pub fn cache_key(identity: &str) -> String {
    let hash = identity.as_bytes().iter().fold(0x6c62272e07bb014262b821756295c58d_u128, |h, b| {
        (h ^ u128::from(*b)).wrapping_mul(0x0000000001000000000000000000013b)
    });
    format!("{hash:032x}")
}
fn decode(bytes: &[u8]) -> Option<egui::ColorImage> {
    if bytes.is_empty() || bytes.len() as u64 > MAX_IMAGE_BYTES {
        return None;
    }
    let mut reader =
        image::ImageReader::new(std::io::Cursor::new(bytes)).with_guessed_format().ok()?;
    let mut limits = image::Limits::default();
    limits.max_image_width = Some(4096);
    limits.max_image_height = Some(4096);
    reader.limits(limits);
    let image = reader.decode().ok()?.thumbnail(144, 144).into_rgba8();
    Some(egui::ColorImage::from_rgba_unmultiplied(
        [image.width() as usize, image.height() as usize],
        image.as_raw(),
    ))
}
fn prune(root: &Path) {
    let Ok(entries) = std::fs::read_dir(root) else {
        return;
    };
    let mut files: Vec<_> = entries
        .flatten()
        .filter(|e| e.path().extension().is_some_and(|s| s == "image"))
        .filter_map(|e| {
            e.metadata()
                .ok()
                .filter(|m| m.is_file())
                .map(|m| (m.modified().ok(), m.len(), e.path()))
        })
        .collect();
    let mut total: u64 = files.iter().map(|f| f.1).sum();
    files.sort_by_key(|f| f.0);
    for (_, bytes, path) in files {
        if total <= CACHE_BUDGET {
            break;
        }
        if std::fs::remove_file(path).is_ok() {
            total = total.saturating_sub(bytes);
        }
    }
}
