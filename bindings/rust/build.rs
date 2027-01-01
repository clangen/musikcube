use std::{env, fs, path::PathBuf};

/* The SDK declares its anonymous enums as constants for fixed-width ABI
types. Clang emits signed Rust aliases for these on MSVC and unsigned ones
on Unix. Normalize the anonymous constant groups while leaving named enums
and the types of C parameters and struct fields as bindgen found them. */
fn normalize_constant_types(bindings: &str) -> String {
    const PREFIX: &str = "pub type _bindgen_ty_";
    bindings
        .split_inclusive(';')
        .map(|part| {
            if let Some((before, declaration)) = part.rsplit_once(PREFIX)
                && let Some((index, ty)) = declaration.split_once('=')
                && index.trim().bytes().all(|byte| byte.is_ascii_digit())
                && ty.split_whitespace().collect::<String>() == "::std::os::raw::c_int;"
            {
                return format!("{before}{PREFIX}{} = ::std::os::raw::c_uint;", index.trim());
            }
            part.to_owned()
        })
        .collect()
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    println!("cargo:rerun-if-env-changed=MUSIKCORE_SDK");
    let sdk = env::var_os("MUSIKCORE_SDK").map(PathBuf::from).unwrap_or_else(|| {
        PathBuf::from(env::var_os("CARGO_MANIFEST_DIR").unwrap()).join("../../build/sdk")
    });
    /* Windows canonicalize adds a verbatim prefix that libclang does not
    accept in its include search flags. Preserve ordinary absolute paths. */
    let sdk = if cfg!(windows) {
        std::path::absolute(sdk)?
    } else {
        sdk.canonicalize()?
    };
    let includes = sdk.join("include");
    let header = includes.join("musikcore/musikcore.h");
    if !header.is_file() {
        return Err(format!("Installed C header missing: {}", header.display()).into());
    }

    let bindings = bindgen::Builder::default()
        /* bindgen cannot evaluate this function-like C macro directly. let
        Clang evaluate the installed header's version rather than duplicating it. */
        .header_contents(
            "musikcore-rust.hpp",
            "#include <musikcore/musikcore.h>\nstatic const uint32_t MC_BINDINGS_ABI_VERSION = MC_ABI_VERSION;\n",
        )
        /* The C++ declarations specify the signedness of each named enum on every platform. */
        .clang_args(["-x", "c++", "-std=c++11"])
        .clang_arg(format!("-I{}", includes.display()))
        .allowlist_function("mc_.*")
        .allowlist_var("MC_.*")
        // named bit groups are independent of the integer mask used in the ABI.
        .allowlist_type("mc_library_capability")
        .allowlist_type("mc_context_flag")
        .prepend_enum_name(false)
        .derive_default(true)
        .parse_callbacks(Box::new(bindgen::CargoCallbacks::new()))
        .generate()?;
    fs::write(
        PathBuf::from(env::var_os("OUT_DIR").unwrap()).join("musikcore.rs"),
        normalize_constant_types(&bindings.to_string()),
    )?;

    let windows = env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows");
    /* the in-tree player links against the existing CMake output. installed
    SDK consumers use the platform's normal layout under the SDK prefix. */
    println!("cargo:rerun-if-env-changed=MUSIKCORE_RUNTIME_DIR");
    println!("cargo:rerun-if-env-changed=MUSIKCORE_LINK_DIR");
    let runtime = env::var_os("MUSIKCORE_RUNTIME_DIR").map(PathBuf::from).unwrap_or_else(|| {
        if windows {
            sdk.join("bin")
        } else {
            sdk.join("share").join("musikcube")
        }
    });
    let link_directory =
        env::var_os("MUSIKCORE_LINK_DIR").map(PathBuf::from).unwrap_or_else(|| {
            if windows {
                sdk.join("lib")
            } else {
                runtime.clone()
            }
        });
    if windows {
        for file in [runtime.join("musikcore.dll"), link_directory.join("musikcore.lib")] {
            if !file.is_file() {
                return Err(
                    format!("Installed Windows SDK file missing: {}", file.display()).into()
                );
            }
        }
    }
    /* plugin discovery must use the same staged SDK as linking, regardless of
    the directory from which the development executable is launched. */
    println!("cargo:rustc-env=MUSIKCORE_DEFAULT_PLUGIN_DIR={}", runtime.join("plugins").display());
    /* Cargo passes native SDK metadata to dependent packages' build scripts. */
    println!("cargo:runtime_dir={}", runtime.display());
    println!("cargo:rustc-link-search=native={}", link_directory.display());
    println!("cargo:rustc-link-lib=dylib=musikcore");
    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("macos") {
        /* let cargo run find the staged SDK without a shell-specific loader
        environment variable. this is a development SDK path, not app bundling. */
        println!("cargo:rustc-link-arg=-Wl,-rpath,{}", runtime.display());
    }
    Ok(())
}
