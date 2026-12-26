// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Runs the wrapper against a host made of Rust functions.

use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};

use super::*;
use crate::text::view;

/// What `t1000_host` points to here.
#[derive(Default)]
struct FakeHost {
    lines: Mutex<Vec<String>>,
    listening: Mutex<Option<(sys::t1000_on_sound, usize)>>,
}

unsafe fn fake<'a>(host: *mut sys::t1000_host) -> &'a FakeHost {
    unsafe { &*host.cast() }
}

impl FakeHost {
    fn add(&self, line: String) {
        self.lines.lock().unwrap().push(line);
    }

    fn give(&self, sound: Option<sys::t1000_sound>) {
        let (on_sound, user_data) = self.listening.lock().unwrap().unwrap();
        let sound = sound.as_ref().map_or(std::ptr::null(), |sound| sound);
        // SAFETY: with what came with the listener, and not after the end.
        unsafe { on_sound.unwrap()(user_data as *mut c_void, sound) };
    }
}

unsafe extern "C" fn log(host: *mut sys::t1000_host, level: i32, message: sys::t1000_string) {
    unsafe { fake(host).add(format!("log {level} {}", view(message))) };
}

unsafe extern "C" fn get_api(host: *mut sys::t1000_host, id: sys::t1000_string) -> *const c_void {
    assert_eq!(unsafe { view(id) }, "t1000.sound/0");
    if unsafe { fake(host) }.lines.lock().unwrap().is_empty() {
        (&raw const SOUND).cast()
    } else {
        std::ptr::null()
    }
}

/// Listens to every tab but "refused".
unsafe extern "C" fn listen(
    host: *mut sys::t1000_host,
    tab: sys::t1000_string,
    on_sound: sys::t1000_on_sound,
    user_data: *mut c_void,
    listener: *mut u64,
) -> i32 {
    if unsafe { view(tab) } == "refused" {
        return sys::T1000_E_NOT_RUNNING;
    }
    unsafe {
        *fake(host).listening.lock().unwrap() = Some((on_sound, user_data as usize));
        *listener = 5;
    }
    sys::T1000_OK
}

unsafe extern "C" fn unlisten(host: *mut sys::t1000_host, listener: u64) {
    unsafe { fake(host).add(format!("unlisten {listener}")) };
}

static SOUND: sys::t1000_sound_api = sys::t1000_sound_api {
    struct_size: size_of::<sys::t1000_sound_api>() as u32,
    reserved: 0,
    listen: Some(listen),
    unlisten: Some(unlisten),
};

static API: sys::t1000_host_api = sys::t1000_host_api {
    struct_size: size_of::<sys::t1000_host_api>() as u32,
    interface_version: 0,
    log: Some(log),
    set_error: None,
    get_api: Some(get_api),
    subscribe: None,
    register_command: None,
    call: None,
    cancel: None,
    reply: None,
};

fn sounds(fake: &FakeHost) -> Option<Sounds> {
    // SAFETY: the tests use it only while |fake| is there.
    let host = unsafe { Host::new((&raw const *fake).cast_mut().cast(), &API) };
    Sounds::of(host)
}

/// Counts how often it is dropped.
struct Counted(Arc<AtomicUsize>);

impl Drop for Counted {
    fn drop(&mut self) {
        self.0.fetch_add(1, Ordering::Relaxed);
    }
}

#[test]
fn a_host_may_have_none() {
    let fake = FakeHost::default();
    fake.add("poor".into());
    assert!(sounds(&fake).is_none());
}

#[test]
fn sound_arrives_until_the_end() {
    let fake = FakeHost::default();
    let heard = Arc::new(Mutex::new(Vec::new()));
    let dropped = Arc::new(AtomicUsize::new(0));
    let (writer, counted) = (heard.clone(), Counted(dropped.clone()));
    let listener = sounds(&fake).unwrap().listen("t-1", move |sound| {
        let _ = &counted;
        let times = sound.map(|sound| (sound.time_us, sound.rate, sound.channels));
        let samples = sound.map_or(vec![], |sound| sound.samples.to_vec());
        writer.lock().unwrap().push((times, samples));
        assert_ne!(sound.map(|sound| sound.time_us), Some(2), "stop");
    });
    assert_eq!(listener, Ok(5));
    let samples = [0.5, -0.5, 0.25, -0.25];
    for time_us in [1, 2] {
        fake.give(Some(sys::t1000_sound {
            time_us,
            samples: samples.as_ptr(),
            rate: 48000,
            channels: 2,
            frames: 2,
            reserved: 0,
        }));
    }
    assert_eq!(dropped.load(Ordering::Relaxed), 0);
    fake.give(None);
    assert_eq!(dropped.load(Ordering::Relaxed), 1);
    let expected = [
        (Some((1, 48000, 2)), samples.to_vec()),
        (Some((2, 48000, 2)), samples.to_vec()),
        (None, vec![]),
    ];
    assert_eq!(*heard.lock().unwrap(), expected);
    let lines = fake.lines.lock().unwrap();
    assert_eq!(lines.len(), 1, "{lines:?}");
    assert!(lines[0].starts_with("log 1 a listener panicked"));
}

#[test]
fn a_refused_listener_is_dropped() {
    let fake = FakeHost::default();
    let sounds = sounds(&fake).unwrap();
    let dropped = Arc::new(AtomicUsize::new(0));
    let counted = Counted(dropped.clone());
    let refused = sounds.listen("refused", move |_| {
        let _ = &counted;
    });
    assert_eq!(refused, Err(HostError::NotRunning));
    assert_eq!(dropped.load(Ordering::Relaxed), 1);
    sounds.unlisten(5);
    assert_eq!(*fake.lines.lock().unwrap(), ["unlisten 5"]);
}
