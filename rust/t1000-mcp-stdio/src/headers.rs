// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The HTTP headers the MCP specification asks for.

use base64::{Engine, prelude::BASE64_STANDARD};
use reqwest::header::{HeaderMap, HeaderName, HeaderValue, USER_AGENT};

use crate::{failure::Failure, message::Call};

pub const SESSION_ID: HeaderName = HeaderName::from_static("mcp-session-id");
const PROTOCOL_VERSION: HeaderName = HeaderName::from_static("mcp-protocol-version");
const METHOD: HeaderName = HeaderName::from_static("mcp-method");
const NAME: HeaderName = HeaderName::from_static("mcp-name");

/// What an older client and T1000 said in `initialize`. Without sessions, T1000
/// does not remember it. Empty for clients that speak 2026-07-28.
#[derive(Default)]
pub struct Introduction {
    /// The version they settled on.
    pub version: Option<String>,
    /// The client's `name/version`.
    pub client: Option<String>,
}

/// The headers of one message. Since 2026-07-28 each message names its version
/// and its client; before that, `initialize` did so for all that follow. The older
/// versions do not know the other headers and ignore them.
pub fn message_headers(call: &Call, introduction: &Introduction) -> Result<HeaderMap, Failure> {
    let mut headers = HeaderMap::new();
    let client = introduction.client.as_deref();
    // T1000 shows this name to people. It works without one, too.
    if let Some(Ok(client)) = client.map(|client| HeaderValue::from_bytes(client.as_bytes())) {
        headers.insert(USER_AGENT, client);
    }
    if let Some(version) = call.version.as_ref().or(introduction.version.as_ref()) {
        headers.insert(PROTOCOL_VERSION, plain_value("protocol version", version)?);
    }
    headers.insert(METHOD, plain_value("method", &call.method)?);
    if let Some(name) = &call.name {
        headers.insert(NAME, plain_value("name", &encoded_name(name))?);
    }
    Ok(headers)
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
            client: None,
        }
    }

    fn settled(version: Option<&str>) -> Introduction {
        Introduction {
            version: version.map(Into::into),
            client: None,
        }
    }

    #[test]
    fn client_that_introduced_itself_is_named_from_then_on() {
        let call = call("tools/list", None, None);
        for (client, expected) in [
            (Some("Agent One/2.1"), Some("Agent One/2.1")),
            (Some("caf\u{e9}/1"), Some("caf\u{e9}/1")),
            (Some("a\nb/1"), None),
            (None, None),
        ] {
            let introduction = Introduction {
                version: None,
                client: client.map(Into::into),
            };
            let headers = message_headers(&call, &introduction).unwrap();
            let agent = headers.get(USER_AGENT).map(HeaderValue::as_bytes);
            assert_eq!(agent, expected.map(str::as_bytes));
        }
    }

    #[test]
    fn message_describes_itself() {
        let call_with_version = call("tools/call", Some("open"), Some("2027-01-01"));
        let headers = message_headers(&call_with_version, &settled(Some("2025-11-25"))).unwrap();
        assert_eq!(headers["mcp-protocol-version"], "2027-01-01");
        assert_eq!(headers["mcp-method"], "tools/call");
        assert_eq!(headers["mcp-name"], "open");
    }

    #[test]
    fn settled_version_is_for_messages_that_name_none() {
        let headers = message_headers(
            &call("tools/list", None, None),
            &settled(Some("2025-11-25")),
        )
        .unwrap();
        assert_eq!(headers["mcp-protocol-version"], "2025-11-25");
        assert!(!headers.contains_key("mcp-name"));
        let headers = message_headers(&call("initialize", None, None), &settled(None)).unwrap();
        assert!(!headers.contains_key("mcp-protocol-version"));
    }

    #[test]
    fn line_breaks_cannot_add_headers() {
        assert!(message_headers(&call("a\r\nX: y", None, None), &settled(None)).is_err());
        assert!(message_headers(&call("a", None, Some("1\n2")), &settled(None)).is_err());
        assert!(message_headers(&call("a", None, None), &settled(Some("1\n2"))).is_err());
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
}
