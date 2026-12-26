/* keep loader search paths and plugin discovery in the same order. packaged
runtimes take precedence over the development SDK embedded at build time. */
pub(crate) const RELATIVE_RUNTIME_DIRS: &[&[&str]] =
    &[&[".."], &["musikcore"], &["musikcore", "share", "musikcube"]];
