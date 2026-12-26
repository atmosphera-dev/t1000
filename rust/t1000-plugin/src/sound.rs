// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! What tabs play. `include/t1000/sound.h` explains it.

use std::ffi::{CStr, c_void};

use t1000_plugin_sys as sys;

use crate::glue::contain;
use crate::host::{Host, HostError};
use crate::text::borrow;

/// The sound of tabs. Copies are the same, and work until the process ends.
#[derive(Clone, Copy)]
pub struct Sounds {
    host: Host,
    api: &'static sys::t1000_sound_api,
}

// SAFETY: the interface allows all functions of the table on any thread.
unsafe impl Send for Sounds {}
// SAFETY: as above, also at the same time.
unsafe impl Sync for Sounds {}

/// A short piece of what a tab plays.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Sound<'a> {
    /// When the tab played the first sample, in microseconds on the clock
    /// `CLOCK_MONOTONIC`.
    pub time_us: i64,
    /// All samples of the first channel, then those of the next.
    pub samples: &'a [f32],
    /// Samples per second in each channel.
    pub rate: i32,
    /// The number of channels.
    pub channels: i32,
}

type OnSound = Box<dyn FnMut(Option<Sound<'_>>) + Send>;

struct Listening {
    host: Host,
    on_sound: OnSound,
}

impl Sounds {
    /// `None` if this T1000 cannot give any.
    pub fn of(host: Host) -> Option<Self> {
        let id = CStr::from_bytes_with_nul(sys::T1000_SOUND)
            .ok()?
            .to_str()
            .ok()?;
        // SAFETY: under this name T1000 has this table, or null, and it stays
        // valid until the process ends.
        let api = unsafe { host.get_api(id).cast::<sys::t1000_sound_api>().as_ref() }?;
        Some(Self { host, api })
    }

    /// Listens to a tab. `on_sound` runs on the delivery thread. It gets `None`
    /// when nothing more comes, and is dropped after that, or here if this
    /// fails. Returns the number for `unlisten()`.
    pub fn listen(
        &self,
        tab: &str,
        on_sound: impl FnMut(Option<Sound<'_>>) + Send + 'static,
    ) -> Result<u64, HostError> {
        let listening = Box::into_raw(Box::new(Listening {
            host: self.host,
            on_sound: Box::new(on_sound),
        }));
        let listen = self.api.listen.expect("a complete table");
        let mut listener = 0;
        // SAFETY: all of these are valid during the call.
        let status = HostError::check(unsafe {
            listen(
                self.host.handle(),
                borrow(tab),
                Some(give),
                listening.cast(),
                &raw mut listener,
            )
        });
        if status.is_err() {
            // SAFETY: T1000 only uses it if it took the call.
            drop(unsafe { Box::from_raw(listening) });
        }
        status.map(|()| listener)
    }

    /// Lets go of a tab. `None` follows.
    pub fn unlisten(&self, listener: u64) {
        let unlisten = self.api.unlisten.expect("a complete table");
        // SAFETY: the host is valid.
        unsafe { unlisten(self.host.handle(), listener) }
    }
}

unsafe extern "C" fn give(user_data: *mut c_void, sound: *const sys::t1000_sound) {
    // SAFETY: `listen()` gave this to T1000, which uses it on one thread and
    // for the last time without a sound. The sound is valid until this returns.
    let (listening, sound) = unsafe { (&mut *user_data.cast::<Listening>(), sound.as_ref()) };
    let given = sound.map(|sound| Sound {
        time_us: sound.time_us,
        // SAFETY: there are that many, see `t1000_sound`.
        samples: unsafe {
            std::slice::from_raw_parts(
                sound.samples,
                sound.channels as usize * sound.frames as usize,
            )
        },
        rate: sound.rate,
        channels: sound.channels,
    });
    if let Err(reason) = contain(|| (listening.on_sound)(given)) {
        listening
            .host
            .log_error(&format!("a listener panicked: {reason}"));
    }
    if sound.is_none() {
        // SAFETY: this was the last time.
        let ended = unsafe { Box::from_raw(user_data.cast::<Listening>()) };
        let host = ended.host;
        if let Err(reason) = contain(move || drop(ended)) {
            host.log_error(&format!("the end of a listener panicked: {reason}"));
        }
    }
}

#[cfg(test)]
mod tests;
