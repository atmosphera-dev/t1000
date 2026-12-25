// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Runs plugins against a host made of Rust functions, which writes down what it
//! is asked to do.

use std::sync::Mutex;

use super::*;
use crate::{Audience, CallerKind, HostError, PageUse, error_json};

type Completion = (sys::t1000_completion, usize);

/// What `t1000_host` points to here.
#[derive(Default)]
struct FakeHost {
    lines: Mutex<Vec<String>>,
    calls: Mutex<Vec<Completion>>,
}

impl FakeHost {
    fn add(&self, line: String) {
        self.lines.lock().unwrap().push(line);
    }

    fn take(&self) -> Vec<String> {
        std::mem::take(&mut self.lines.lock().unwrap())
    }

    /// Completes the oldest call.
    fn complete(&self, outcome: i32, json: &str) {
        let (done, user_data) = self.calls.lock().unwrap().remove(0);
        // SAFETY: once, with what came with the call.
        unsafe { done.unwrap()(user_data as *mut c_void, outcome, borrow(json)) };
    }
}

/// The fake host behind a handle.
unsafe fn fake<'a>(host: *mut sys::t1000_host) -> &'a FakeHost {
    unsafe { &*host.cast() }
}

unsafe extern "C" fn log(host: *mut sys::t1000_host, level: i32, message: sys::t1000_string) {
    unsafe { fake(host).add(format!("log {level} {}", view(message))) };
}

unsafe extern "C" fn set_error(host: *mut sys::t1000_host, message: sys::t1000_string) {
    unsafe { fake(host).add(format!("set_error {}", view(message))) };
}

unsafe extern "C" fn get_api(_: *mut sys::t1000_host, _: sys::t1000_string) -> *const c_void {
    std::ptr::null()
}

unsafe extern "C" fn subscribe(host: *mut sys::t1000_host, prefix: sys::t1000_string) -> i32 {
    unsafe { fake(host).add(format!("subscribe {}", view(prefix))) };
    sys::T1000_OK
}

unsafe extern "C" fn register_command(
    host: *mut sys::t1000_host,
    name: sys::t1000_string,
    description: sys::t1000_string,
    schema: sys::t1000_string,
    audience: i32,
    page_use: i32,
) -> i32 {
    let line = unsafe {
        format!(
            "register {} {} {} {audience} {page_use}",
            view(name),
            view(description),
            view(schema)
        )
    };
    unsafe { fake(host).add(line) };
    sys::T1000_E_EXISTS
}

/// Takes every call but those of "refused".
unsafe extern "C" fn call(
    host: *mut sys::t1000_host,
    command: sys::t1000_string,
    parameters: sys::t1000_string,
    caller: *const sys::t1000_caller,
    done: sys::t1000_completion,
    user_data: *mut c_void,
    number: *mut u64,
) -> i32 {
    let (command, parameters) = unsafe { (view(command), view(parameters)) };
    if command == "refused" {
        return sys::T1000_E_NOT_RUNNING;
    }
    let host = unsafe { fake(host) };
    // SAFETY: null or valid during the call.
    let caller = unsafe { caller.as_ref() }.map(|caller| {
        let label = unsafe { view(caller.label) };
        format!(" for {} {label}", caller.kind)
    });
    let caller = caller.unwrap_or_default();
    host.add(format!("call {command} {parameters}{caller}"));
    host.calls.lock().unwrap().push((done, user_data as usize));
    unsafe { *number = 7 };
    sys::T1000_OK
}

unsafe extern "C" fn cancel(host: *mut sys::t1000_host, number: u64) -> i32 {
    unsafe { fake(host).add(format!("cancel {number}")) };
    sys::T1000_OK
}

/// Takes every answer but "[]".
unsafe extern "C" fn reply(
    host: *mut sys::t1000_host,
    call: u64,
    outcome: i32,
    json: sys::t1000_string,
) -> i32 {
    let json = unsafe { view(json) };
    if json == "[]" {
        return sys::T1000_E_INVALID;
    }
    unsafe { fake(host).add(format!("reply {call} {outcome} {json}")) };
    sys::T1000_OK
}

static API: sys::t1000_host_api = sys::t1000_host_api {
    struct_size: size_of::<sys::t1000_host_api>() as u32,
    interface_version: 0,
    log: Some(log),
    set_error: Some(set_error),
    get_api: Some(get_api),
    subscribe: Some(subscribe),
    register_command: Some(register_command),
    call: Some(call),
    cancel: Some(cancel),
    reply: Some(reply),
};

/// A panic with this panics again when it is dropped, and so does that one.
struct WorstPanic;

impl Drop for WorstPanic {
    fn drop(&mut self) {
        std::panic::panic_any(WorstPanic);
    }
}

/// An error that cannot say what it is, and cannot be dropped either.
#[derive(Debug)]
struct WorstProblem;

impl std::fmt::Display for WorstProblem {
    fn fmt(&self, _: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        panic!("no words");
    }
}

impl std::error::Error for WorstProblem {}

impl Drop for WorstProblem {
    fn drop(&mut self) {
        panic!("no end");
    }
}

/// Does what its configuration says.
struct TestPlugin {
    host: Host,
    config: String,
}

impl Drop for TestPlugin {
    fn drop(&mut self) {
        self.host.log_info("dropped");
    }
}

impl Plugin for TestPlugin {
    const ID: &str = "test";
    const VERSION: &str = "1.0";

    fn create(host: Host, config: &str) -> Result<Self, Problem> {
        match config {
            "create fails" => Err("no disk".into()),
            "create panics" => panic!("no {}", "disk"),
            "create panics worst" => std::panic::panic_any(WorstPanic),
            "create fails worst" => Err(WorstProblem.into()),
            _ => Ok(Self {
                host,
                config: config.to_owned(),
            }),
        }
    }

    fn start(&mut self) -> Result<(), Problem> {
        match self.config.as_str() {
            "start fails" => Err(HostError::Exists.into()),
            "start panics" => panic!("no disk"),
            _ => Ok(()),
        }
    }

    fn stop(self) {
        self.host.log_info("stop");
        if self.config == "stop panics" {
            panic!("no disk");
        }
        if self.config == "worst" {
            std::panic::panic_any(WorstPanic);
        }
    }

    fn on_event(&mut self, name: &str, json: &str) {
        self.host.log_info(&format!("{name} {json}"));
        if name == "panic" {
            panic!("no disk");
        }
        if name == "worst" {
            std::panic::panic_any(WorstPanic);
        }
    }

    fn on_command(&mut self, command: &str, parameters: &str, call: Call) {
        match command {
            "test.ok" => call.reply(Ok(parameters)).unwrap(),
            "test.error" => call.reply(Err(&error_json("a", "B."))).unwrap(),
            "test.invalid" => assert_eq!(call.reply(Ok("[]")), Err(HostError::Invalid)),
            "test.number" => {
                assert_eq!(call.number(), 7);
                assert_eq!(call.caller().label, "Ann");
                assert_eq!(call.caller().kind, CallerKind::Person);
                std::thread::spawn(move || call.reply(Ok("{}")))
                    .join()
                    .unwrap()
                    .unwrap();
            }
            "test.panic" => panic!("no disk"),
            _ => {}
        }
    }
}

/// Runs a plugin with this configuration as T1000 does.
struct Running {
    host: Box<FakeHost>,
    status: i32,
    functions: *const sys::t1000_plugin_api,
    this: *mut c_void,
}

impl Running {
    fn create(config: &str) -> Self {
        let mut running = Self {
            host: Box::default(),
            status: 0,
            functions: std::ptr::null(),
            this: std::ptr::null_mut(),
        };
        let entry = entry::<TestPlugin>().0;
        // SAFETY: all of this is valid as long as the test runs.
        running.status = unsafe {
            entry.create.unwrap()(
                running.handle(),
                &API,
                borrow(config),
                &mut running.functions,
                &mut running.this,
            )
        };
        running
    }

    fn handle(&self) -> *mut sys::t1000_host {
        std::ptr::from_ref(&*self.host).cast_mut().cast()
    }

    fn functions(&self) -> &sys::t1000_plugin_api {
        assert_eq!(self.status, sys::T1000_OK);
        // SAFETY: the plugin's table is static.
        unsafe { &*self.functions }
    }

    fn start(&self) -> i32 {
        unsafe { self.functions().start.unwrap()(self.this) }
    }

    fn event(&self, name: &str) -> Vec<String> {
        unsafe { self.functions().on_event.unwrap()(self.this, borrow(name), borrow("{}")) };
        self.host.take()
    }

    fn command(&self, name: &str) -> Vec<String> {
        let parameters = borrow("{\"a\":1}");
        let caller = sys::t1000_caller {
            label: borrow("Ann"),
            kind: sys::T1000_PERSON,
            reserved: 0,
        };
        let on_command = self.functions().on_command.unwrap();
        unsafe { on_command(self.this, 7, borrow(name), parameters, &caller) };
        self.host.take()
    }

    fn stop(self) -> Vec<String> {
        unsafe { self.functions().stop.unwrap()(self.this) };
        self.host.take()
    }
}

const NOT_ANSWERED: &str = "reply 7 1 {\"code\":\"failed\",\"message\":\"The plugin did not \
                            answer this command. See the log of T1000.\"}";

#[test]
fn the_entry_describes_the_plugin() {
    let entry = entry::<TestPlugin>().0;
    assert_eq!(entry.struct_size, 56);
    assert_eq!((entry.interface_min, entry.interface_max), (0, 0));
    // SAFETY: both texts are static.
    unsafe {
        assert_eq!(view(entry.id), "test");
        assert_eq!(view(entry.version), "1.0");
    }
}

#[test]
fn runs_from_create_to_stop() {
    let running = Running::create("{}");
    assert_eq!(running.start(), sys::T1000_OK);
    assert_eq!(running.event("tab.ended"), ["log 3 tab.ended {}"]);
    assert_eq!(running.stop(), ["log 3 stop", "log 3 dropped"]);
}

#[test]
fn says_why_it_does_not_start() {
    for (config, reason) in [
        ("create fails", "no disk"),
        ("create panics", "it panicked: no disk"),
        ("create panics worst", "it panicked: no reason given"),
        ("create fails worst", "its error panicked: no words"),
    ] {
        let running = Running::create(config);
        assert_eq!(running.status, sys::T1000_E_FAILED);
        assert_eq!(running.host.take(), [format!("set_error {reason}")]);
    }
    for (config, reason) in [
        ("start fails", "there is already a command of this name"),
        ("start panics", "it panicked: no disk"),
    ] {
        let running = Running::create(config);
        assert_eq!(running.start(), sys::T1000_E_FAILED);
        assert_eq!(
            running.host.take(),
            [format!("set_error {reason}"), "log 3 dropped".to_owned()]
        );
    }
}

#[test]
fn panics_stay_inside() {
    let running = Running::create("stop panics");
    assert_eq!(
        running.event("panic"),
        ["log 3 panic {}", "log 1 on_event() panicked: no disk"]
    );
    assert_eq!(
        running.command("test.panic"),
        [NOT_ANSWERED, "log 1 on_command() panicked: no disk"]
    );
    assert_eq!(
        running.stop(),
        [
            "log 3 stop",
            "log 3 dropped",
            "log 1 the stop panicked: no disk"
        ]
    );
}

#[test]
fn panics_that_panic_again_stay_inside() {
    let running = Running::create("worst");
    assert_eq!(
        running.event("worst"),
        [
            "log 3 worst {}",
            "log 1 on_event() panicked: no reason given"
        ]
    );
    // SAFETY: the fake host outlives this.
    let host = unsafe { Host::new(running.handle(), &API) };
    host.call("tab.open", "{}", |_| std::panic::panic_any(WorstPanic))
        .unwrap();
    running.host.take();
    running.host.complete(sys::T1000_RESULT, "{}");
    assert_eq!(
        running.host.take(),
        ["log 1 a completion panicked: no reason given"]
    );
    assert_eq!(
        running.stop(),
        [
            "log 3 stop",
            "log 3 dropped",
            "log 1 the stop panicked: no reason given"
        ]
    );
}

#[test]
fn every_command_gets_one_answer() {
    let running = Running::create("{}");
    assert_eq!(running.command("test.ok"), ["reply 7 0 {\"a\":1}"]);
    assert_eq!(
        running.command("test.error"),
        ["reply 7 1 {\"code\":\"a\",\"message\":\"B.\"}"]
    );
    assert_eq!(running.command("test.number"), ["reply 7 0 {}"]);
    assert_eq!(running.command("test.invalid"), [NOT_ANSWERED]);
    assert_eq!(running.command("test.forgotten"), [NOT_ANSWERED]);
}

#[test]
fn the_host_passes_everything_on() {
    let running = Running::create("{}");
    // SAFETY: the fake host outlives this.
    let host = unsafe { Host::new(running.handle(), &API) };
    host.log_error("a");
    host.log_warning("b");
    assert_eq!(host.subscribe("tab."), Ok(()));
    assert_eq!(
        host.register_command("test.a", "Text.", "{}", Audience::People, PageUse::See),
        Err(HostError::Exists)
    );
    assert_eq!(
        running.host.take(),
        [
            "log 1 a",
            "log 2 b",
            "subscribe tab.",
            "register test.a Text. {} 1 1"
        ]
    );
    let ann = Caller {
        label: "Ann".to_owned(),
        kind: CallerKind::Person,
    };
    assert_eq!(host.call("tab.open", "{}", |_| {}), Ok(7));
    host.call_for(&ann, "tab.close", "{}", |_| {}).unwrap();
    assert_eq!(host.cancel(7), Ok(()));
    assert_eq!(
        running.host.take(),
        [
            "call tab.open {}",
            "call tab.close {} for 1 Ann",
            "cancel 7"
        ]
    );
    running.host.complete(sys::T1000_RESULT, "{}");
    running.host.complete(sys::T1000_RESULT, "{}");
}

/// Counts how often it is dropped.
struct Token(std::sync::Arc<Mutex<u32>>);

impl Drop for Token {
    fn drop(&mut self) {
        *self.0.lock().unwrap() += 1;
    }
}

#[test]
fn completions_run_once_and_are_dropped() {
    let running = Running::create("{}");
    // SAFETY: the fake host outlives this.
    let host = unsafe { Host::new(running.handle(), &API) };
    let dropped = std::sync::Arc::new(Mutex::new(0));
    for text in ["ok", "error", "panic"] {
        let token = Token(dropped.clone());
        host.call("tab.open", "{}", move |outcome| {
            let _token = token;
            host.log_info(&format!("{text} {outcome:?}"));
            assert_ne!(text, "panic", "on purpose");
        })
        .unwrap();
    }
    running.host.take();
    assert_eq!(*dropped.lock().unwrap(), 0);
    running.host.complete(sys::T1000_RESULT, "{}");
    running.host.complete(sys::T1000_ERROR, "{}");
    assert_eq!(
        running.host.take(),
        ["log 3 ok Ok(\"{}\")", "log 3 error Err(\"{}\")"]
    );
    running.host.complete(sys::T1000_RESULT, "{}");
    let lines = running.host.take();
    assert_eq!(lines.len(), 2);
    assert!(
        lines[1].starts_with("log 1 a completion panicked: "),
        "{lines:?}"
    );
    assert_eq!(*dropped.lock().unwrap(), 3);

    let token = Token(dropped.clone());
    let status = host.call("refused", "{}", move |_| drop(token));
    assert_eq!(status, Err(HostError::NotRunning));
    assert_eq!(*dropped.lock().unwrap(), 4);
}
