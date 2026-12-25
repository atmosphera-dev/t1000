// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The HTTP headers the MCP specification asks for.

use base64::{Engine, prelude::BASE64_STANDARD};
use reqwest::header::{HeaderMap, HeaderName, HeaderValue};

use crate::{failure::Failure, message::Call};

pub const SESSION_ID: HeaderName = HeaderName::from_static("mcp-session-id");
pub const LAST_EVENT_ID: HeaderName = HeaderName::from_static("last-event-id");
const PROTOCOL_VERSION: HeaderName = HeaderName::from_static("mcp-protocol-version");
const METHOD: HeaderName = HeaderName::from_static("mcp-method");
const NAME: HeaderName = HeaderName::from_static("mcp-name");

/// The first version without sessions. Messages outside a session that do not
/// name a version are sent as this one.
const FIRST_SESSIONLESS_VERSION: &str = "2026-07-28";

/// Headers since 2026-07-28: each message describes itself.
pub fn sessionless_headers(call: &Call) -> Result<HeaderMap, Failure> {
    let version = call.version.as_deref().unwrap_or(FIRST_SESSIONLESS_VERSION);
    let mut headers = HeaderMap::new();
    headers.insert(PROTOCOL_VERSION, plain_value("protocol version", version)?);
    headers.insert(METHOD, plain_value("method", &call.method)?);
    if let Some(name) = &call.name {
        headers.insert(NAME, plain_value("name", &encoded_name(name))?);
    }
    Ok(headers)
}

/// Headers up to 2025-11-25: a session, once `initialize` has opened one.
pub fn session_headers(version: &HeaderValue, id: Option<&HeaderValue>) -> HeaderMap {
    let mut headers = HeaderMap::new();
    headers.insert(PROTOCOL_VERSION, version.clone());
    if let Some(id) = id {
        headers.insert(SESSION_ID, id.clone());
    }
    headers
}

fn plain_value(what: &str, value: &str) -> Result<HeaderValue, Failure> {
    HeaderValue::from_str(value).map_err(|_| {
        Failure::invalid_request(format!("The {what} has characters MCP does not allow"))
    })
}

/// Names that a header cannot carry as they are travel as Base64. So do names
/// that look as if they were already encoded.
fn encoded_name(name: &str) -> String {
    let printable = name.bytes().all(|byte| matches!(byte, b' '..=b'~'));
    let padded = name.starts_with(' ') || name.ends_with(' ');
    let looks_encoded = name.starts_with("=?base64?") && name.ends_with("?=");
    if printable && !padded && !looks_encoded {
        name.to_owned()
    } else {
        format!("=?base64?{}?=", BASE64_STANDARD.encode(name))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn call(method: &str, name: Option<&str>, version: Option<&str>) -> Call {
        Call {
            method: method.into(),
            name: name.map(Into::into),
            version: version.map(Into::into),
        }
    }

    #[test]
    fn sessionless_message_describes_itself() {
        let headers =
            sessionless_headers(&call("tools/call", Some("open"), Some("2027-01-01"))).unwrap();
        assert_eq!(headers["mcp-protocol-version"], "2027-01-01");
        assert_eq!(headers["mcp-method"], "tools/call");
        assert_eq!(headers["mcp-name"], "open");
        let headers = sessionless_headers(&call("notifications/x", None, None)).unwrap();
        assert_eq!(headers["mcp-protocol-version"], "2026-07-28");
        assert!(!headers.contains_key("mcp-name"));
    }

    #[test]
    fn line_breaks_cannot_add_headers() {
        assert!(sessionless_headers(&call("a\r\nX: y", None, None)).is_err());
        assert!(sessionless_headers(&call("a", None, Some("1\n2"))).is_err());
    }

    // The examples of the specification, section "Value Encoding".
    #[test]
    fn names_are_encoded_as_the_specification_shows() {
        for (name, encoded) in [
            ("us-west1", "us-west1"),
            ("Hello, 世界", "=?base64?SGVsbG8sIOS4lueVjA==?="),
            (" padded ", "=?base64?IHBhZGRlZCA=?="),
            ("line1\nline2", "=?base64?bGluZTEKbGluZTI=?="),
            ("=?base64?literal?=", "=?base64?PT9iYXNlNjQ/bGl0ZXJhbD89?="),
        ] {
            assert_eq!(encoded_name(name), encoded);
        }
    }

    #[test]
    fn session_id_is_sent_only_if_there_is_one() {
        let version = HeaderValue::from_static("2025-11-25");
        let id = HeaderValue::from_static("s1");
        let headers = session_headers(&version, Some(&id));
        assert_eq!(headers["mcp-protocol-version"], "2025-11-25");
        assert_eq!(headers["mcp-session-id"], "s1");
        assert!(!session_headers(&version, None).contains_key("mcp-session-id"));
    }
}
