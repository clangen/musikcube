#[cfg(any(not(target_os = "windows"), test))]
use std::path::Path;
use std::path::PathBuf;

/* follow the dynamic loader's runtime order. stop at the first library so a
missing plugin folder cannot silently mix that core with another SDK's plugins. */
#[cfg(any(not(target_os = "windows"), test))]
fn locate(executable: &Path, staged_plugins: &Path) -> Result<PathBuf, String> {
    let directory = executable.parent().ok_or("Executable directory is unavailable")?;
    let library =
        format!("{}musikcore{}", std::env::consts::DLL_PREFIX, std::env::consts::DLL_SUFFIX);
    let mut candidates: Vec<PathBuf> = crate::runtime_layout::RELATIVE_RUNTIME_DIRS
        .iter()
        .map(|parts| parts.iter().fold(directory.to_owned(), |path, part| path.join(part)))
        .collect();
    if let Some(runtime) = staged_plugins.parent() {
        candidates.push(runtime.to_owned());
    }

    for runtime in candidates {
        if runtime.join(&library).is_file() {
            let plugins = runtime.join("plugins");
            return require_plugins(runtime, plugins);
        }
    }
    Err("No musikcore runtime found beside the executable, in its musikcore/ directory, or in the development SDK. Set MUSIKCORE_PLUGIN_DIR to select plugins explicitly.".into())
}

fn require_plugins(runtime: PathBuf, plugins: PathBuf) -> Result<PathBuf, String> {
    if plugins.is_dir() {
        Ok(plugins)
    } else {
        Err(format!(
            "musikcore found at {}, but its plugins directory is missing",
            runtime.display()
        ))
    }
}

#[cfg(target_os = "windows")]
fn loaded_runtime() -> Result<PathBuf, String> {
    use std::{ffi::c_void, os::windows::ffi::OsStringExt};

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetModuleHandleW(name: *const u16) -> *mut c_void;
        fn GetModuleFileNameW(module: *mut c_void, name: *mut u16, size: u32) -> u32;
    }

    /* Windows resolves immediate imports before main. Open the actual module
    path so plugin lookup follows the runtime selected by the Windows loader. */
    let name: Vec<u16> = "musikcore.dll\0".encode_utf16().collect();
    let module = unsafe { GetModuleHandleW(name.as_ptr()) };
    if module.is_null() {
        return Err(std::io::Error::last_os_error().to_string());
    }
    let mut name = vec![0; 32_768];
    let length =
        unsafe { GetModuleFileNameW(module, name.as_mut_ptr(), name.len() as u32) } as usize;
    if length == 0 || length >= name.len() {
        return Err(std::io::Error::last_os_error().to_string());
    }
    let path = PathBuf::from(std::ffi::OsString::from_wide(&name[..length]));
    let runtime = path.parent().ok_or("Loaded musikcore has no directory")?;
    require_plugins(runtime.to_owned(), runtime.join("plugins"))
}

/* an explicit override remains useful for development and custom deployments.
normal discovery uses the executable location rather than the working directory. */
pub fn plugins() -> Result<PathBuf, String> {
    if let Some(directory) = std::env::var_os("MUSIKCORE_PLUGIN_DIR") {
        return Ok(directory.into());
    }
    #[cfg(target_os = "windows")]
    {
        loaded_runtime()
    }
    #[cfg(not(target_os = "windows"))]
    {
        let executable = std::env::current_exe().map_err(|error| error.to_string())?;
        locate(&executable, ::musikcore::default_plugin_directory())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};
    static NEXT: AtomicU64 = AtomicU64::new(0);

    struct Fixture(PathBuf);
    impl Fixture {
        /* private directories keep discovery tests independent of installed SDKs. */
        fn new() -> Self {
            let path = Path::new(env!("CARGO_MANIFEST_DIR"))
                .join("../../../build/runtime-path-tests")
                .join(format!("{}-{}", std::process::id(), NEXT.fetch_add(1, Ordering::Relaxed)));
            std::fs::create_dir_all(path.join("bin")).unwrap();
            Self(path)
        }
        /* only filenames matter here; no native library is loaded by these tests. */
        fn runtime(&self, relative: &str, plugins: bool) -> PathBuf {
            let root = self.0.join(relative);
            std::fs::create_dir_all(&root).unwrap();
            std::fs::write(
                root.join(format!(
                    "{}musikcore{}",
                    std::env::consts::DLL_PREFIX,
                    std::env::consts::DLL_SUFFIX
                )),
                [],
            )
            .unwrap();
            if plugins {
                std::fs::create_dir(root.join("plugins")).unwrap();
            }
            root
        }
    }
    impl Drop for Fixture {
        /* remove the private fixture after every test, including assertion failures. */
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn shared_bin_precedes_a_previous_package() {
        let fixture = Fixture::new();
        let local = fixture.runtime("bin", true);
        fixture.runtime("bin/musikcore", true);
        assert_eq!(
            locate(&local.join("musikcube-egui"), &fixture.0.join("absent/plugins")).unwrap(),
            local.join("plugins")
        );
    }

    #[test]
    fn adjacent_runtime_works_without_the_development_sdk() {
        /* distribution puts the native runtime inside binary-dir/musikcore. */
        let fixture = Fixture::new();
        let bundled = fixture.runtime("bin/musikcore", true);
        assert_eq!(
            locate(&fixture.0.join("bin/musikcube"), &fixture.0.join("absent/plugins")).unwrap(),
            bundled.join("plugins")
        );
    }

    #[test]
    fn bundle_precedes_an_old_flat_build_and_the_development_sdk() {
        /* match loader precedence so libraries and plugins cannot cross versions. */
        let fixture = Fixture::new();
        let staged = fixture.runtime("sdk", true);
        let parent = fixture.runtime("bin", true);
        let executable = fixture.0.join("bin/release/musikcube-egui");
        std::fs::create_dir_all(executable.parent().unwrap()).unwrap();
        assert_eq!(
            locate(&executable, &staged.join("plugins")).unwrap().canonicalize().unwrap(),
            parent.join("plugins").canonicalize().unwrap()
        );
        let bundle = fixture.runtime("bin/release/musikcore", true);
        assert_eq!(locate(&executable, &staged.join("plugins")).unwrap(), bundle.join("plugins"));
    }

    #[test]
    fn missing_plugins_does_not_fall_through_to_another_core() {
        /* a partial runtime must report its missing assets, not use another SDK. */
        let fixture = Fixture::new();
        fixture.runtime("bin/musikcore", false);
        let staged = fixture.runtime("sdk", true);
        assert!(
            locate(&fixture.0.join("bin/musikcube"), &staged.join("plugins"))
                .unwrap_err()
                .contains("plugins directory is missing")
        );
    }
}
