// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
use std::ffi::c_void;
use std::fmt;

use t1000_plugin_sys as sys;

use crate::caller::{Audience, Caller, PageUse};
use crate::glue::contain;
use crate::text::{borrow, view};

/// How a call to a command ended: `Ok` with the result, a JSON object, or `Err`
/// with a JSON object that has a `code`, a `message` and maybe `details`.
pub type Outcome<'a> = Result<&'a str, &'a str>;

/// Why T1000 did not do what a function of [`Host`] asked for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum HostError {
    /// An argument is wrong. T1000 has written the reason to its log.
    Invalid,
    /// The plugin has not been started yet, or T1000 is shutting down.
    NotRunning,
    /// There is already a command of this name.
    Exists,
    /// The call is not open any more.
    NoCall,
    /// A status this crate does not know.
    Other(i32),
}

impl HostError {
    pub(crate) fn check(status: sys::t1000_status) -> Result<(), Self> {
        Err(match status {
            sys::T1000_OK => return Ok(()),
            sys::T1000_E_INVALID => Self::Invalid,
            sys::T1000_E_NOT_RUNNING => Self::NotRunning,
            sys::T1000_E_EXISTS => Self::Exists,
            sys::T1000_E_NO_CALL => Self::NoCall,
            other => Self::Other(other),
        })
    }
}

impl fmt::Display for HostError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Invalid => write!(formatter, "T1000 refused an argument, see its log"),
            Self::NotRunning => write!(formatter, "the plugin is not running"),
            Self::Exists => write!(formatter, "there is already a command of this name"),
            Self::NoCall => write!(formatter, "the call is not open any more"),
            Self::Other(status) => write!(formatter, "T1000 returned status {status}"),
        }
    }
}

impl std::error::Error for HostError {}

/// T1000, for the plugin to call from any thread. No function waits for anything.
/// Copies are the same host, and work until the process ends.
#[derive(Clone, Copy)]
pub struct Host {
    host: *mut sys::t1000_host,
    api: &'static sys::t1000_host_api,
}

// SAFETY: the interface allows all functions of the host on any thread.
unsafe impl Send for Host {}
// SAFETY: as above, also at the same time.
unsafe impl Sync for Host {}

/// Calls a function of the host's table. T1000 fills in all of them.
macro_rules! host_call {
    ($host:expr, $function:ident $(, $argument:expr)*) => {{
        let function = $host.api.$function.expect("a complete table");
        // SAFETY: `new()` got a valid host and table, and all texts are borrowed
        // from arguments that outlive the call.
        unsafe { function($host.host $(, $argument)*) }
    }};
}

impl Host {
    /// # Safety
    ///
    /// Both must be what T1000 gave to `create()`.
    pub(crate) unsafe fn new(host: *mut sys::t1000_host, api: *const sys::t1000_host_api) -> Self {
        // SAFETY: T1000's table stays valid until the process ends.
        let api = unsafe { &*api };
        Self { host, api }
    }

    /// Writes an error to T1000's log.
    pub fn log_error(&self, message: &str) {
        host_call!(self, log, sys::T1000_LOG_ERROR, borrow(message));
    }

    /// Writes a warning to T1000's log.
    pub fn log_warning(&self, message: &str) {
        host_call!(self, log, sys::T1000_LOG_WARNING, borrow(message));
    }

    /// Writes a message to T1000's log.
    pub fn log_info(&self, message: &str) {
        host_call!(self, log, sys::T1000_LOG_INFO, borrow(message));
    }

    /// The table of an additional part, or null.
    pub(crate) fn get_api(&self, id: &str) -> *const c_void {
        host_call!(self, get_api, borrow(id))
    }

    /// For the functions of an additional part.
    pub(crate) fn handle(&self) -> *mut sys::t1000_host {
        self.host
    }

    /// Asks for all events whose name starts with `prefix`, `""` for all.
    pub fn subscribe(&self, prefix: &str) -> Result<(), HostError> {
        HostError::check(host_call!(self, subscribe, borrow(prefix)))
    }

    /// Offers a command. The name is the plugin's ID, `.` and more words.
    /// `schema` is a JSON Schema for the parameters, of the form that
    /// `plugin.h` describes at `register_command`.
    pub fn register_command(
        &self,
        name: &str,
        description: &str,
        schema: &str,
        audience: Audience,
        page_use: PageUse,
    ) -> Result<(), HostError> {
        HostError::check(host_call!(
            self,
            register_command,
            borrow(name),
            borrow(description),
            borrow(schema),
            audience.code(),
            page_use.code()
        ))
    }

    /// Calls a command for the plugin itself. `parameters` is a JSON object. If
    /// this returns `Ok`, `done` runs once, on the delivery thread; otherwise it
    /// is dropped here. Returns the number of the call, for
    /// [`cancel`](Self::cancel).
    pub fn call(
        &self,
        command: &str,
        parameters: &str,
        done: impl FnOnce(Outcome<'_>) + Send + 'static,
    ) -> Result<u64, HostError> {
        self.call_as(None, command, parameters, done)
    }

    /// The same for `caller`.
    pub fn call_for(
        &self,
        caller: &Caller,
        command: &str,
        parameters: &str,
        done: impl FnOnce(Outcome<'_>) + Send + 'static,
    ) -> Result<u64, HostError> {
        self.call_as(Some(caller), command, parameters, done)
    }

    fn call_as(
        &self,
        caller: Option<&Caller>,
        command: &str,
        parameters: &str,
        done: impl FnOnce(Outcome<'_>) + Send + 'static,
    ) -> Result<u64, HostError> {
        let caller = caller.map(Caller::lend);
        let caller = caller.as_ref().map_or(std::ptr::null(), std::ptr::from_ref);
        let pending = Box::into_raw(Box::new(Pending {
            host: *self,
            done: Box::new(done),
        }));
        let mut number = 0;
        let status = HostError::check(host_call!(
            self,
            call,
            borrow(command),
            borrow(parameters),
            caller,
            Some(complete),
            pending.cast(),
            &raw mut number
        ));
        if status.is_err() {
            // SAFETY: T1000 only uses it if it took the call.
            drop(unsafe { Box::from_raw(pending) });
        }
        status.map(|()| number)
    }

    /// Gives up a call of this plugin. It completes with the error `cancelled`,
    /// unless its answer is on the way already. Does nothing if it is over.
    pub fn cancel(&self, number: u64) -> Result<(), HostError> {
        HostError::check(host_call!(self, cancel, number))
    }

    pub(crate) fn reply(&self, call: u64, outcome: Outcome<'_>) -> Result<(), HostError> {
        let (kind, json) = match outcome {
            Ok(result) => (sys::T1000_RESULT, result),
            Err(error) => (sys::T1000_ERROR, error),
        };
        HostError::check(host_call!(self, reply, call, kind, borrow(json)))
    }

    pub(crate) fn set_error(&self, message: &str) {
        host_call!(self, set_error, borrow(message));
    }
}

/// A call that has not completed.
struct Pending {
    host: Host,
    done: Box<dyn FnOnce(Outcome<'_>) + Send>,
}

unsafe extern "C" fn complete(user_data: *mut c_void, outcome: i32, json: sys::t1000_string) {
    // SAFETY: `call()` gave this to T1000, which gives it back once.
    let pending = unsafe { Box::from_raw(user_data.cast::<Pending>()) };
    // SAFETY: the text is valid until this function returns.
    let json = unsafe { view(json) };
    let host = pending.host;
    let result = contain(|| {
        (pending.done)(if outcome == sys::T1000_RESULT {
            Ok(&json)
        } else {
            Err(&json)
        });
    });
    if let Err(reason) = result {
        host.log_error(&format!("a completion panicked: {reason}"));
    }
}
