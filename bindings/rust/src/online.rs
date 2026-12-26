use crate::{
    Context, Request, Result,
    context::Pending,
    error::{check, owned},
    ffi,
    library::status,
};
use std::{ffi::c_void, ptr};
/// A Last.fm authorization token and the URL to open in a browser. Keep the
/// token until the user authorizes the app, then call complete_lastfm_link.
#[derive(Clone, PartialEq, Eq)]
pub struct LastfmLink {
    /// Authorization token to pass back after browser approval.
    pub token: String,
    /// Authorization URL to open in the user's browser.
    pub url: String,
}

unsafe extern "C" fn text_done(code: i32, value: ffi::mc_string_view, data: *mut c_void) {
    unsafe {
        Pending::finish(data, || status(code, ptr::null(), "online request", || owned(value)));
    }
}

unsafe extern "C" fn link_done(
    code: i32,
    token: ffi::mc_string_view,
    url: ffi::mc_string_view,
    data: *mut c_void,
) {
    unsafe {
        Pending::finish(data, || {
            status(code, ptr::null(), "request Last.fm link", || {
                Ok(LastfmLink {
                    token: owned(token)?,
                    url: owned(url)?,
                })
            })
        });
    }
}

unsafe extern "C" fn account(code: i32, value: ffi::mc_string_view, data: *mut c_void) {
    unsafe {
        *data.cast::<Result<String>>() =
            status(code, ptr::null(), "read Last.fm account", || owned(value));
    }
}

impl Context {
    /// Find lyrics through installed providers. Completes once on dispatch or
    /// shutdown; provider availability and network failures remain typed errors.
    pub fn find_lyrics(
        &self,
        artist: &str,
        title: &str,
        done: impl FnOnce(Result<String>) + 'static,
    ) -> Result<Request> {
        let artist = crate::error::c_string(artist)?;

        let title = crate::error::c_string(title)?;
        self.submit("find lyrics", done, |data, id| unsafe {
            ffi::mc_lyrics_find_async(
                self.as_raw(),
                artist.as_ptr(),
                title.as_ptr(),
                Some(text_done),
                data,
                id,
            )
        })
    }
    /// Request a browser authorization link. Completion runs during dispatch.
    pub fn request_lastfm_link(
        &self,
        done: impl FnOnce(Result<LastfmLink>) + 'static,
    ) -> Result<Request> {
        self.submit("request Last.fm link", done, |data, id| unsafe {
            ffi::mc_lastfm_request_link_async(self.as_raw(), Some(link_done), data, id)
        })
    }
    /// Finish authorization and persist credentials. Completion returns the
    /// account name on dispatch; call after the user approves the browser link.
    pub fn complete_lastfm_link(
        &self,
        token: &str,
        done: impl FnOnce(Result<String>) + 'static,
    ) -> Result<Request> {
        let token = crate::error::c_string(token)?;
        self.submit("complete Last.fm link", done, |data, id| unsafe {
            ffi::mc_lastfm_complete_link_async(
                self.as_raw(),
                token.as_ptr(),
                Some(text_done),
                data,
                id,
            )
        })
    }
    /// Read the linked account. An unlinked account returns NotFound.
    pub fn lastfm_account(&self) -> Result<String> {
        self.ensure_running()?;

        let mut out = Ok(String::new());
        check("read Last.fm account", unsafe {
            ffi::mc_lastfm_read_account(Some(account), ptr::from_mut(&mut out).cast())
        })?;
        out
    }
    /// Remove persisted Last.fm credentials. Repeating this is harmless.
    pub fn unlink_lastfm(&self) -> Result<()> {
        self.ensure_running()?;
        check("unlink Last.fm", unsafe { ffi::mc_lastfm_unlink() })
    }
}
