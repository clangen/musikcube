/* a previous build may have left an older core in bin/. search the selected
configuration and its bundled runtime before falling back to the parent. */
pub(crate) const RELATIVE_RUNTIME_DIRS: &[&[&str]] =
    &[&["."], &["musikcore"], &["musikcore", "share", "musikcube"], &[".."]];
