// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! What tabs show. `include/t1000/pictures.h` explains it.

use std::ffi::{CStr, c_void};
use std::ptr::NonNull;

use t1000_plugin_sys as sys;

use crate::glue::contain;
use crate::host::{Host, HostError};
use crate::text::borrow;

/// The pictures of tabs. Copies are the same, and work until the process ends.
#[derive(Clone, Copy)]
pub struct Pictures {
    host: Host,
    api: &'static sys::t1000_pictures_api,
}

// SAFETY: the interface allows all functions of the table on any thread.
unsafe impl Send for Pictures {}
// SAFETY: as above, also at the same time.
unsafe impl Sync for Pictures {}

/// What is new in a tab.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Notice {
    /// What happened.
    pub kind: NoticeKind,
    /// When it happened, in microseconds on the clock `CLOCK_MONOTONIC`.
    pub time_us: i64,
    /// The width of the picture in pixels, for `New` and `Resized`.
    pub width: i32,
    /// The height of the picture in pixels, for `New` and `Resized`.
    pub height: i32,
}

/// The kinds of a [`Notice`].
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum NoticeKind {
    /// There is a picture to take. The next one is announced once it is taken.
    New,
    /// The pictures from now on have another size.
    Resized,
    /// A blindfold is on. A picture not taken yet is gone.
    Hidden,
    /// It is off again. A new picture is on its way.
    Shown,
    /// The last notice: the tab is gone, there never was one, or the plugin has
    /// let go of it.
    Ended,
    /// A kind this crate does not know.
    Other(i32),
}

/// A picture of a tab, which goes back to T1000 when it is dropped.
pub struct Picture {
    pictures: Pictures,
    picture: NonNull<sys::t1000_picture>,
}

// SAFETY: a picture never changes, and may be given back on any thread.
unsafe impl Send for Picture {}
// SAFETY: as above.
unsafe impl Sync for Picture {}

/// Rows of pixels from the top. A pixel has 4 bytes: blue, green, red and alpha,
/// with the colors already multiplied by alpha.
#[derive(Clone, Copy)]
pub struct Pixels<'a> {
    /// All rows, with what is between them.
    pub data: &'a [u8],
    /// Bytes from one row to the next.
    pub stride: usize,
    /// Pixels in a row.
    pub width: usize,
    /// The number of rows.
    pub height: usize,
}

struct Following {
    host: Host,
    on_notice: Box<dyn FnMut(Notice) + Send>,
}

impl Pictures {
    /// `None` if this T1000 cannot give any.
    pub fn of(host: Host) -> Option<Self> {
        let id = CStr::from_bytes_with_nul(sys::T1000_PICTURES)
            .ok()?
            .to_str()
            .ok()?;
        // SAFETY: under this name T1000 has this table, or null, and it stays
        // valid until the process ends.
        let api = unsafe { host.get_api(id).cast::<sys::t1000_pictures_api>().as_ref() }?;
        Some(Self { host, api })
    }

    /// Follows a tab. `on_notice` runs on the delivery thread, and is dropped
    /// after `Ended`, or here if this fails. Returns the number for the other
    /// functions.
    pub fn follow(
        &self,
        tab: &str,
        on_notice: impl FnMut(Notice) + Send + 'static,
    ) -> Result<u64, HostError> {
        let following = Box::into_raw(Box::new(Following {
            host: self.host,
            on_notice: Box::new(on_notice),
        }));
        let follow = self.api.follow.expect("a complete table");
        let mut follower = 0;
        // SAFETY: all of these are valid during the call.
        let status = HostError::check(unsafe {
            follow(
                self.host.handle(),
                borrow(tab),
                Some(notify),
                following.cast(),
                &raw mut follower,
            )
        });
        if status.is_err() {
            // SAFETY: T1000 only uses it if it took the call.
            drop(unsafe { Box::from_raw(following) });
        }
        status.map(|()| follower)
    }

    /// Lets go of a tab. `Ended` follows.
    pub fn unfollow(&self, follower: u64) {
        let unfollow = self.api.unfollow.expect("a complete table");
        // SAFETY: the host is valid.
        unsafe { unfollow(self.host.handle(), follower) }
    }

    /// The newest picture, if there is one that has not been taken.
    pub fn take(&self, follower: u64) -> Option<Picture> {
        let take = self.api.take.expect("a complete table");
        // SAFETY: the host is valid.
        let picture = unsafe { take(self.host.handle(), follower) };
        Some(Picture {
            pictures: *self,
            picture: NonNull::new(picture.cast_mut())?,
        })
    }
}

impl Picture {
    fn get(&self) -> &sys::t1000_picture {
        // SAFETY: T1000 keeps it until it is given back.
        unsafe { self.picture.as_ref() }
    }

    /// When the tab showed this first, in microseconds on `CLOCK_MONOTONIC`.
    pub fn time_us(&self) -> i64 {
        self.get().time_us
    }

    /// Pixels for each CSS pixel.
    pub fn scale(&self) -> f64 {
        self.get().scale
    }

    /// The page.
    pub fn page(&self) -> Pixels<'_> {
        // SAFETY: T1000 keeps the pixels as long as the picture.
        unsafe { Pixels::read(&self.get().page) }
    }

    /// The open list of a `<select>`, and where its upper left corner is, in
    /// pixels of the page.
    pub fn list(&self) -> Option<(Pixels<'_>, i32, i32)> {
        let picture = self.get();
        if picture.list.data.is_null() {
            return None;
        }
        // SAFETY: as in `page()`.
        let pixels = unsafe { Pixels::read(&picture.list) };
        Some((pixels, picture.list_x, picture.list_y))
    }
}

impl Drop for Picture {
    fn drop(&mut self) {
        let release = self.pictures.api.release.expect("a complete table");
        // SAFETY: it came from `take()`, and nobody uses it after this.
        unsafe { release(self.pictures.host.handle(), self.picture.as_ptr()) }
    }
}

impl<'a> Pixels<'a> {
    /// # Safety
    ///
    /// The pixels must be as described at `t1000_pixels`, for as long as `'a`.
    unsafe fn read(pixels: &sys::t1000_pixels) -> Self {
        let stride = pixels.stride as usize;
        let height = pixels.height as usize;
        Self {
            // SAFETY: the caller promises it.
            data: unsafe { std::slice::from_raw_parts(pixels.data, stride * height) },
            stride,
            width: pixels.width as usize,
            height,
        }
    }
}

impl From<i32> for NoticeKind {
    fn from(kind: i32) -> Self {
        match kind {
            sys::T1000_PICTURE_NEW => Self::New,
            sys::T1000_PICTURE_RESIZED => Self::Resized,
            sys::T1000_PICTURE_HIDDEN => Self::Hidden,
            sys::T1000_PICTURE_SHOWN => Self::Shown,
            sys::T1000_PICTURE_ENDED => Self::Ended,
            other => Self::Other(other),
        }
    }
}

unsafe extern "C" fn notify(user_data: *mut c_void, notice: *const sys::t1000_picture_notice) {
    // SAFETY: `follow()` gave this to T1000, which uses it on one thread and
    // for the last time with the end. The notice is valid until this returns.
    let (following, notice) = unsafe { (&mut *user_data.cast::<Following>(), &*notice) };
    let told = Notice {
        kind: notice.kind.into(),
        time_us: notice.time_us,
        width: notice.width,
        height: notice.height,
    };
    if let Err(reason) = contain(|| (following.on_notice)(told)) {
        following
            .host
            .log_error(&format!("a notice of a picture panicked: {reason}"));
    }
    if told.kind == NoticeKind::Ended {
        // SAFETY: this was the last time.
        let ended = unsafe { Box::from_raw(user_data.cast::<Following>()) };
        let host = ended.host;
        if let Err(reason) = contain(move || drop(ended)) {
            host.log_error(&format!("the end of a follower panicked: {reason}"));
        }
    }
}

#[cfg(test)]
mod tests;
