// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
use std::borrow::Cow;
use std::fmt::Write;

use t1000_plugin_sys::t1000_string;

/// Lends `text` to T1000 for one call.
pub(crate) const fn borrow(text: &str) -> t1000_string {
    t1000_string {
        data: text.as_ptr().cast(),
        size: text.len(),
    }
}

/// The text T1000 lends to the plugin.
///
/// # Safety
///
/// `text` must be valid as described at `t1000_string`, for as long as `'a`.
pub(crate) unsafe fn view<'a>(text: t1000_string) -> Cow<'a, str> {
    if text.data.is_null() {
        return Cow::Borrowed("");
    }
    // SAFETY: the caller promises that there are |size| bytes.
    let bytes = unsafe { std::slice::from_raw_parts(text.data.cast::<u8>(), text.size) };
    String::from_utf8_lossy(bytes)
}

/// An error to answer a call with. `code` is a short word for programs, of
/// lower-case letters, digits and `-`, starting with a letter. `message` tells a
/// person or an agent what to do.
pub fn error_json(code: &str, message: &str) -> String {
    format!(
        "{{\"code\":{},\"message\":{}}}",
        json_string(code),
        json_string(message)
    )
}

fn json_string(text: &str) -> String {
    let mut json = String::from("\"");
    for character in text.chars() {
        match character {
            '"' | '\\' => json.extend(['\\', character]),
            '\0'..='\x1f' => {
                write!(json, "\\u{:04x}", u32::from(character)).expect("a String takes all text");
            }
            _ => json.push(character),
        }
    }
    json.push('"');
    json
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn error_json_escapes_text() {
        let message = "a \"b\" \\ \n \u{1} caf\u{e9}";
        let json: serde_json::Value =
            serde_json::from_str(&error_json("no-disk", message)).unwrap();
        assert_eq!(
            json,
            serde_json::json!({"code": "no-disk", "message": message})
        );
    }

    #[test]
    fn text_goes_to_c_and_back() {
        // SAFETY: both texts are valid while they are used.
        unsafe {
            assert_eq!(view(borrow("caf\u{e9}")), "caf\u{e9}");
            assert_eq!(view(borrow("")), "");
            let nothing = t1000_string {
                data: std::ptr::null(),
                size: 0,
            };
            assert_eq!(view(nothing), "");
        }
    }
}
