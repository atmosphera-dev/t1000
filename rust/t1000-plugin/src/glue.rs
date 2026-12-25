// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The C functions T1000 calls, for a type that implements [`Plugin`].

use std::any::Any;
use std::ffi::c_void;
use std::panic::{AssertUnwindSafe, catch_unwind};

use t1000_plugin_sys as sys;

use crate::caller::Caller;
use crate::text::{borrow, view};
use crate::{Call, Host, Plugin, Problem};

/// The entry of a library, for [`export_plugin!`](crate::export_plugin).
#[repr(transparent)]
pub struct Entry(sys::t1000_entry);

// SAFETY: nobody changes it, and its texts are static.
unsafe impl Sync for Entry {}

/// The entry for the plugin `P`.
pub const fn entry<P: Plugin>() -> Entry {
    Entry(sys::t1000_entry {
        struct_size: size_of::<sys::t1000_entry>() as u32,
        interface_min: sys::T1000_INTERFACE_VERSION as u32,
        interface_max: sys::T1000_INTERFACE_VERSION as u32,
        reserved: 0,
        id: borrow(P::ID),
        version: borrow(P::VERSION),
        create: Some(create::<P>),
    })
}

/// What `self` points to.
struct Instance<P> {
    host: Host,
    plugin: P,
}

impl<P: Plugin> Instance<P> {
    const FUNCTIONS: sys::t1000_plugin_api = sys::t1000_plugin_api {
        struct_size: size_of::<sys::t1000_plugin_api>() as u32,
        reserved: 0,
        start: Some(start::<P>),
        stop: Some(stop::<P>),
        on_event: Some(on_event::<P>),
        on_command: Some(on_command::<P>),
        get_extension: None,
    };

    /// Runs `action`, and logs a panic in it.
    fn guard(&mut self, function: &str, action: impl FnOnce(&mut P)) {
        if let Err(reason) = contain(|| action(&mut self.plugin)) {
            self.host
                .log_error(&format!("{function} panicked: {reason}"));
        }
    }
}

/// Runs `action`. If it panics, returns the text of the panic, and lets nothing
/// of it get further.
pub(crate) fn contain<T>(action: impl FnOnce() -> T) -> Result<T, String> {
    catch_unwind(AssertUnwindSafe(action)).map_err(|panic| {
        let reason = describe_panic(&*panic).to_owned();
        // What came with the panic may panic when it is dropped. What comes with
        // that panic may do so as well, so it is never dropped.
        if let Err(another) = catch_unwind(AssertUnwindSafe(|| drop(panic))) {
            std::mem::forget(another);
        }
        reason
    })
}

/// The text of a panic.
fn describe_panic(panic: &(dyn Any + Send)) -> &str {
    if let Some(text) = panic.downcast_ref::<&str>() {
        text
    } else if let Some(text) = panic.downcast_ref::<String>() {
        text
    } else {
        "no reason given"
    }
}

/// Runs a part of the start. Tells the host why it failed.
fn try_start<T>(host: Host, action: impl FnOnce() -> Result<T, Problem>) -> Option<T> {
    let reason = match contain(action) {
        Ok(Ok(value)) => return Some(value),
        Ok(Err(problem)) => {
            let text = contain(|| problem.to_string());
            // Not in one step: a panic while another one unwinds ends the process.
            let _ = contain(|| drop(problem));
            text.unwrap_or_else(|panic| format!("its error panicked: {panic}"))
        }
        Err(panic) => format!("it panicked: {panic}"),
    };
    host.set_error(&reason);
    None
}

unsafe extern "C" fn create<P: Plugin>(
    host: *mut sys::t1000_host,
    api: *const sys::t1000_host_api,
    config: sys::t1000_string,
    functions: *mut *const sys::t1000_plugin_api,
    self_out: *mut *mut c_void,
) -> sys::t1000_status {
    // SAFETY: these come from T1000, and the text is valid until this returns.
    let (host, config) = unsafe { (Host::new(host, api), view(config)) };
    let Some(plugin) = try_start(host, || P::create(host, &config)) else {
        return sys::T1000_E_FAILED;
    };
    // SAFETY: T1000 gives valid places for both.
    unsafe {
        *functions = &Instance::<P>::FUNCTIONS;
        *self_out = Box::into_raw(Box::new(Instance { host, plugin })).cast();
    }
    sys::T1000_OK
}

/// # Safety
///
/// `this` must be what `create()` made for the same `P`, and not be in use: T1000
/// calls the functions of a plugin one at a time.
unsafe fn instance<'a, P>(this: *mut c_void) -> &'a mut Instance<P> {
    // SAFETY: as above.
    unsafe { &mut *this.cast() }
}

unsafe extern "C" fn start<P: Plugin>(this: *mut c_void) -> sys::t1000_status {
    // SAFETY: called by T1000 as `instance()` needs it.
    let running = unsafe { instance::<P>(this) };
    let host = running.host;
    if try_start(host, || running.plugin.start()).is_some() {
        return sys::T1000_OK;
    }
    // SAFETY: after a failed start, T1000 does not use it any more.
    let failed = unsafe { Box::from_raw(this.cast::<Instance<P>>()) };
    drop_guarded(host, move || drop(failed));
    sys::T1000_E_FAILED
}

unsafe extern "C" fn stop<P: Plugin>(this: *mut c_void) {
    // SAFETY: this is the last time T1000 uses it.
    let stopping = unsafe { Box::from_raw(this.cast::<Instance<P>>()) };
    let host = stopping.host;
    drop_guarded(host, move || stopping.plugin.stop());
}

/// Runs the end of the plugin, and logs a panic in it.
fn drop_guarded(host: Host, action: impl FnOnce()) {
    if let Err(reason) = contain(action) {
        host.log_error(&format!("the stop panicked: {reason}"));
    }
}

unsafe extern "C" fn on_event<P: Plugin>(
    this: *mut c_void,
    name: sys::t1000_string,
    json: sys::t1000_string,
) {
    // SAFETY: called by T1000 as `instance()` needs it, with valid texts.
    let (running, name, json) = unsafe { (instance::<P>(this), view(name), view(json)) };
    running.guard("on_event()", |plugin| plugin.on_event(&name, &json));
}

unsafe extern "C" fn on_command<P: Plugin>(
    this: *mut c_void,
    call: u64,
    command: sys::t1000_string,
    parameters: sys::t1000_string,
    caller: *const sys::t1000_caller,
) {
    // SAFETY: called by T1000 as `instance()` needs it, with valid texts.
    let (running, command, parameters, caller) = unsafe {
        (
            instance::<P>(this),
            view(command),
            view(parameters),
            Caller::read(&*caller),
        )
    };
    // A panic drops the call, which answers it.
    let call = Call::new(running.host, call, caller);
    running.guard("on_command()", |plugin| {
        plugin.on_command(&command, &parameters, call);
    });
}

#[cfg(test)]
mod tests;
