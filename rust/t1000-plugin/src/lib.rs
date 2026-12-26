// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Write T1000 plugins in safe Rust.
//!
//! Implement [`Plugin`], export it with [`export_plugin!`], and build a `cdylib`.
//! `include/t1000/plugin.h` explains the commands, the events and the life of a
//! plugin. This crate adds types, and keeps panics inside the plugin; for that,
//! build with `panic = "unwind"`, the default.
//!
//! T1000 calls everything here on one thread of the plugin's own, its delivery
//! thread, one at a time. **Never wait there for a completion, an event or a
//! command:** they arrive on the same thread.
//!
//! ```
//! use t1000_plugin::{Host, Plugin, Problem, export_plugin};
//!
//! struct Example(Host);
//!
//! impl Plugin for Example {
//!     const ID: &str = "example";
//!     const VERSION: &str = "1.0";
//!
//!     fn create(host: Host, _config: &str) -> Result<Self, Problem> {
//!         Ok(Self(host))
//!     }
//!
//!     fn start(&mut self) -> Result<(), Problem> {
//!         self.0.log_info("hello");
//!         Ok(())
//!     }
//! }
//!
//! export_plugin!(Example);
//! ```
#![deny(unsafe_op_in_unsafe_fn)]
#![warn(missing_docs)]

mod call;
mod caller;
mod glue;
mod host;
mod pictures;
mod sound;
mod text;

pub use call::Call;
pub use caller::{Audience, Caller, CallerKind, PageUse};
#[doc(hidden)]
pub use glue::{Entry, entry};
pub use host::{Host, HostError, Outcome};
pub use pictures::{Notice, NoticeKind, Picture, Pictures, Pixels};
pub use sound::{Sound, Sounds};
pub use text::error_json;

/// Why a plugin does not start. Any error or text can be turned into one with
/// `?` or `into()`. T1000 shows it to the person who started it.
pub type Problem = Box<dyn std::error::Error>;

/// A plugin. A panic in any of its functions is written to T1000's log and does
/// not get further.
pub trait Plugin: Sized + 'static {
    /// Names the plugin, also in front of its commands: a word of lower-case
    /// letters, digits and `-`, starting with a letter.
    const ID: &'static str;

    /// The version of the plugin, for people. Must not be empty.
    const VERSION: &'static str;

    /// Makes the plugin's state. `config` is the JSON object the configuration
    /// has for this plugin. Of the host, only the log works in here.
    fn create(host: Host, config: &str) -> Result<Self, Problem>;

    /// Starts the work: registers commands, subscribes to events, starts
    /// threads. If this fails or panics, the plugin is dropped, and
    /// [`stop`](Self::stop) is not called.
    fn start(&mut self) -> Result<(), Problem> {
        Ok(())
    }

    /// Ends the work, and must end the plugin's threads. The calls the plugin
    /// has made are all completed, and nothing else is called after this.
    fn stop(self) {}

    /// An event the plugin has subscribed to. `json` is an object.
    fn on_event(&mut self, name: &str, json: &str) {
        let _ = (name, json);
    }

    /// Somebody called a command the plugin has registered. `parameters` is a
    /// JSON object that fits the command's schema. Answer through `call`, now or
    /// later, from any thread.
    fn on_command(&mut self, command: &str, parameters: &str, call: Call) {
        let _ = (command, parameters, call);
    }
}

/// Exports a type that implements [`Plugin`] as the plugin of this library. Use
/// it once.
#[macro_export]
macro_rules! export_plugin {
    ($plugin:ty) => {
        /// What T1000 looks for in this library.
        #[allow(non_upper_case_globals)]
        #[unsafe(no_mangle)]
        pub static t1000_plugin_entry: $crate::Entry = $crate::entry::<$plugin>();
    };
}
