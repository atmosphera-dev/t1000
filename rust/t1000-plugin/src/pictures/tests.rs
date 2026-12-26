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
    following: Mutex<Option<(sys::t1000_on_picture, usize)>>,
    picture: Mutex<Option<Box<sys::t1000_picture>>>,
}

static PIXELS: [u8; 16] = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];

unsafe fn fake<'a>(host: *mut sys::t1000_host) -> &'a FakeHost {
    unsafe { &*host.cast() }
}

impl FakeHost {
    fn add(&self, line: String) {
        self.lines.lock().unwrap().push(line);
    }

    fn take_lines(&self) -> Vec<String> {
        std::mem::take(&mut self.lines.lock().unwrap())
    }

    fn tell(&self, kind: i32) {
        let (on_notice, user_data) = self.following.lock().unwrap().unwrap();
        let notice = sys::t1000_picture_notice {
            kind,
            reserved: 0,
            time_us: 12,
            width: 2,
            height: 1,
        };
        // SAFETY: with what came with the follower, and not after the end.
        unsafe { on_notice.unwrap()(user_data as *mut c_void, &notice) };
    }
}

unsafe extern "C" fn log(host: *mut sys::t1000_host, level: i32, message: sys::t1000_string) {
    unsafe { fake(host).add(format!("log {level} {}", view(message))) };
}

unsafe extern "C" fn get_api(_: *mut sys::t1000_host, id: sys::t1000_string) -> *const c_void {
    assert_eq!(unsafe { view(id) }, "t1000.pictures/0");
    (&raw const PICTURES).cast()
}

unsafe extern "C" fn no_api(_: *mut sys::t1000_host, _: sys::t1000_string) -> *const c_void {
    std::ptr::null()
}

/// Follows every tab but "refused".
unsafe extern "C" fn follow(
    host: *mut sys::t1000_host,
    tab: sys::t1000_string,
    on_notice: sys::t1000_on_picture,
    user_data: *mut c_void,
    follower: *mut u64,
) -> i32 {
    if unsafe { view(tab) } == "refused" {
        return sys::T1000_E_NOT_RUNNING;
    }
    unsafe {
        *fake(host).following.lock().unwrap() = Some((on_notice, user_data as usize));
        *follower = 5;
    }
    sys::T1000_OK
}

unsafe extern "C" fn unfollow(host: *mut sys::t1000_host, follower: u64) {
    unsafe { fake(host).add(format!("unfollow {follower}")) };
}

unsafe extern "C" fn take(host: *mut sys::t1000_host, _: u64) -> *const sys::t1000_picture {
    let picture = unsafe { fake(host) }.picture.lock().unwrap().take();
    picture.map_or(std::ptr::null(), |picture| {
        Box::into_raw(picture).cast_const()
    })
}

unsafe extern "C" fn release(host: *mut sys::t1000_host, picture: *const sys::t1000_picture) {
    let picture = unsafe { Box::from_raw(picture.cast_mut()) };
    unsafe { fake(host).add(format!("release {}", picture.time_us)) };
}

static PICTURES: sys::t1000_pictures_api = sys::t1000_pictures_api {
    struct_size: size_of::<sys::t1000_pictures_api>() as u32,
    reserved: 0,
    follow: Some(follow),
    unfollow: Some(unfollow),
    take: Some(take),
    release: Some(release),
};

const fn host_api(get_api: Option<GetApi>) -> sys::t1000_host_api {
    sys::t1000_host_api {
        struct_size: size_of::<sys::t1000_host_api>() as u32,
        interface_version: 0,
        log: Some(log),
        set_error: None,
        get_api,
        subscribe: None,
        register_command: None,
        call: None,
        cancel: None,
        reply: None,
    }
}

type GetApi = unsafe extern "C" fn(*mut sys::t1000_host, sys::t1000_string) -> *const c_void;

static API: sys::t1000_host_api = host_api(Some(get_api));
static POOR_API: sys::t1000_host_api = host_api(Some(no_api));

fn pictures(fake: &FakeHost) -> Pictures {
    // SAFETY: the tests use it only while |fake| is there.
    let host = unsafe { Host::new((&raw const *fake).cast_mut().cast(), &API) };
    Pictures::of(host).unwrap()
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
    // SAFETY: as in `pictures()`.
    let host = unsafe { Host::new((&raw const fake).cast_mut().cast(), &POOR_API) };
    assert!(Pictures::of(host).is_none());
}

#[test]
fn notices_arrive_until_the_end() {
    let fake = FakeHost::default();
    let heard = Arc::new(Mutex::new(Vec::new()));
    let dropped = Arc::new(AtomicUsize::new(0));
    let (writer, counted) = (heard.clone(), Counted(dropped.clone()));
    let follower = pictures(&fake).follow("t-1", move |notice| {
        let _ = &counted;
        writer.lock().unwrap().push(notice.kind);
        assert_eq!((notice.time_us, notice.width, notice.height), (12, 2, 1));
        assert_ne!(notice.kind, NoticeKind::Hidden, "stop");
    });
    assert_eq!(follower, Ok(5));
    for kind in [1, 2, 3, 4, 77] {
        fake.tell(kind);
    }
    assert_eq!(dropped.load(Ordering::Relaxed), 0);
    fake.tell(5);
    assert_eq!(dropped.load(Ordering::Relaxed), 1);
    use NoticeKind::*;
    assert_eq!(
        *heard.lock().unwrap(),
        [New, Resized, Hidden, Shown, Other(77), Ended]
    );
    let lines = fake.take_lines();
    assert_eq!(lines.len(), 1, "{lines:?}");
    assert!(lines[0].starts_with("log 1 a notice of a picture panicked"));
}

#[test]
fn a_refused_follower_is_dropped() {
    let fake = FakeHost::default();
    let dropped = Arc::new(AtomicUsize::new(0));
    let counted = Counted(dropped.clone());
    let refused = pictures(&fake).follow("refused", move |_| {
        let _ = &counted;
    });
    assert_eq!(refused, Err(HostError::NotRunning));
    assert_eq!(dropped.load(Ordering::Relaxed), 1);
    pictures(&fake).unfollow(5);
    assert_eq!(fake.take_lines(), ["unfollow 5"]);
}

#[test]
fn a_picture_goes_back_when_it_is_dropped() {
    let fake = FakeHost::default();
    assert!(pictures(&fake).take(5).is_none());
    let pixels = sys::t1000_pixels {
        data: PIXELS.as_ptr(),
        stride: 8,
        width: 1,
        height: 2,
    };
    let nothing = sys::t1000_pixels {
        data: std::ptr::null(),
        stride: 0,
        width: 0,
        height: 0,
    };
    for list in [nothing, pixels] {
        *fake.picture.lock().unwrap() = Some(Box::new(sys::t1000_picture {
            time_us: 34,
            page: pixels,
            scale: 2.0,
            list,
            list_x: 3,
            list_y: -4,
        }));
        let picture = pictures(&fake).take(5).unwrap();
        assert_eq!((picture.time_us(), picture.scale()), (34, 2.0));
        let page = picture.page();
        assert_eq!((page.stride, page.width, page.height), (8, 1, 2));
        assert_eq!(page.data, PIXELS);
        assert_eq!(picture.list().is_some(), !list.data.is_null());
        if let Some((list, x, y)) = picture.list() {
            assert_eq!((list.data.len(), x, y), (16, 3, -4));
        }
        assert!(fake.take_lines().is_empty());
        drop(picture);
        assert_eq!(fake.take_lines(), ["release 34"]);
    }
}
