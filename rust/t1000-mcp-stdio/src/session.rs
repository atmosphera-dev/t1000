// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The session that protocol versions up to 2025-11-25 work in.

use reqwest::{
    Response,
    header::{HeaderMap, HeaderValue},
};
use serde_json::Value;

use crate::{
    headers::{SESSION_ID, session_headers},
    message::ServiceMessage,
};

pub struct Session {
    id: Option<HeaderValue>,
    version: HeaderValue,
    /// The client's `initialize` and its ID, to open a new session after a
    /// restart of the service.
    pub initialize: String,
    pub initialize_id: Value,
}

impl Session {
    pub fn id_in(response: &Response) -> Option<HeaderValue> {
        response.headers().get(SESSION_ID).cloned()
    }

    /// Returns nothing if the answer to `initialize` is an error.
    pub fn opened(
        initialize: String,
        initialize_id: Value,
        id: Option<HeaderValue>,
        answer: &ServiceMessage,
    ) -> Option<Self> {
        let version = HeaderValue::from_str(answer.negotiated_version()?).ok()?;
        Some(Self {
            id,
            version,
            initialize,
            initialize_id,
        })
    }

    pub fn has_id(&self) -> bool {
        self.id.is_some()
    }

    pub fn headers(&self) -> HeaderMap {
        session_headers(&self.version, self.id.as_ref())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn opened(answer: &str) -> Option<Session> {
        let answer = ServiceMessage::read(answer.as_bytes()).unwrap();
        let id = Some(HeaderValue::from_static("s1"));
        Session::opened("{}".into(), Value::from(0), id, &answer)
    }

    #[test]
    fn session_uses_the_version_the_service_chose() {
        let session = opened(r#"{"id": 0, "result": {"protocolVersion": "2025-06-18"}}"#).unwrap();
        assert!(session.has_id());
        assert_eq!(session.headers()["mcp-protocol-version"], "2025-06-18");
        assert_eq!(session.headers()["mcp-session-id"], "s1");
    }

    #[test]
    fn refused_initialize_opens_no_session() {
        assert!(opened(r#"{"id": 0, "error": {"code": 1, "message": "no"}}"#).is_none());
    }
}
