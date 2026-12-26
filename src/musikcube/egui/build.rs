#[path = "runtime-layout.rs"]
mod runtime_layout;

use std::{env, path::PathBuf};

fn main() {
    /* link arguments on an rlib do not propagate to its consumers. the bindings
    crate publishes its SDK runtime path through Cargo's links metadata. */
    let runtime = env::var("DEP_MUSIKCORE_RUNTIME_DIR")
        .expect("musikcore bindings must publish their SDK runtime directory");
    println!("cargo:rerun-if-changed=runtime-layout.rs");
    let target = env::var("CARGO_CFG_TARGET_OS").unwrap();
    let origin = match target.as_str() {
        "macos" => "@executable_path",
        "linux" => "$ORIGIN",
        _ => return,
    };
    for parts in runtime_layout::RELATIVE_RUNTIME_DIRS {
        let relative: PathBuf = parts.iter().collect();
        println!("cargo:rustc-link-arg=-Wl,-rpath,{origin}/{}", relative.display());
    }
    println!("cargo:rustc-link-arg=-Wl,-rpath,{runtime}");
}
