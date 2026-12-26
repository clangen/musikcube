use crate::ffi;

/// A projected metadata key. Use `track_fields` for built-in keys.
#[derive(Clone, Copy, Debug, Eq, PartialEq, Hash)]
pub struct TrackField<'a>(&'a str);

impl<'a> TrackField<'a> {
    /// Opt in to a tag defined by the library.
    pub fn custom(name: &'a str) -> crate::Result<Self> {
        if name.is_empty() || name.contains('\0') {
            return Err(crate::Error::binding(
                crate::ErrorKind::InvalidArgument,
                "metadata field",
                "a metadata field needs a nonempty name without NUL bytes",
            ));
        }
        Ok(Self(name))
    }

    /// The exact key understood by the native library.
    pub const fn as_str(self) -> &'a str {
        self.0
    }
}

/* the installed C header is authoritative. strip its terminating NUL at
compile time rather than duplicating key strings in the maintained wrapper. */
const fn key(bytes: &[u8]) -> &str {
    let (value, _) = bytes.split_at(bytes.len() - 1);
    match std::str::from_utf8(value) {
        Ok(value) => value,
        Err(_) => panic!("musikcore key is not UTF-8"),
    }
}

/// Built-in metadata keys. Libraries can also expose additional tag keys.
pub mod track_fields {
    use super::{TrackField, ffi, key};

    /// Key for id.
    pub const ID: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_ID));

    /// Key for title.
    pub const TITLE: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_TITLE));

    /// Key for track.
    pub const TRACK: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_TRACK));

    /// Key for disc.
    pub const DISC: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_DISC));

    /// Key for bpm.
    pub const BPM: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_BPM));

    /// Key for duration.
    pub const DURATION: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_DURATION));

    /// Key for filesize.
    pub const FILESIZE: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_FILESIZE));

    /// Key for filename.
    pub const FILENAME: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_FILENAME));

    /// Key for filetime.
    pub const FILETIME: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_FILETIME));

    /// Key for thumbnail id.
    pub const THUMBNAIL_ID: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_THUMBNAIL_ID));

    /// Key for visual genre id.
    pub const VISUAL_GENRE_ID: TrackField<'static> =
        TrackField(key(ffi::MC_TRACK_FIELD_VISUAL_GENRE_ID));

    /// Key for visual artist id.
    pub const VISUAL_ARTIST_ID: TrackField<'static> =
        TrackField(key(ffi::MC_TRACK_FIELD_VISUAL_ARTIST_ID));

    /// Key for album artist id.
    pub const ALBUM_ARTIST_ID: TrackField<'static> =
        TrackField(key(ffi::MC_TRACK_FIELD_ALBUM_ARTIST_ID));

    /// Key for album id.
    pub const ALBUM_ID: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_ALBUM_ID));

    /// Key for path id.
    pub const PATH_ID: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_PATH_ID));

    /// Key for source id.
    pub const SOURCE_ID: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_SOURCE_ID));

    /// Key for external id.
    pub const EXTERNAL_ID: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_EXTERNAL_ID));

    /// Key for rating.
    pub const RATING: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_RATING));

    /// Key for lyrics.
    pub const LYRICS: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_LYRICS));

    /// Key for last played.
    pub const LAST_PLAYED: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_LAST_PLAYED));

    /// Key for play count.
    pub const PLAY_COUNT: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_PLAY_COUNT));

    /// Key for date added.
    pub const DATE_ADDED: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_DATE_ADDED));

    /// Key for date updated.
    pub const DATE_UPDATED: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_DATE_UPDATED));

    /// Key for album.
    pub const ALBUM: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_ALBUM));

    /// Key for artist.
    pub const ARTIST: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_ARTIST));

    /// Key for album artist.
    pub const ALBUM_ARTIST: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_ALBUM_ARTIST));

    /// Key for genre.
    pub const GENRE: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_GENRE));

    /// Key for directory.
    pub const DIRECTORY: TrackField<'static> = TrackField(key(ffi::MC_TRACK_FIELD_DIRECTORY));
}
