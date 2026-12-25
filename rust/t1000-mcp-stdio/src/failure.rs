// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! What the client is told when a message cannot be relayed.

use serde_json::{Value, json};

/// The message did not reach T1000 or was turned away: sending it again is safe.
const NOT_DELIVERED: i64 = 1;
/// T1000 got the message but no usable answer came back.
const NO_ANSWER: i64 = 2;
const PARSE_ERROR: i64 = -32700;
const INVALID_REQUEST: i64 = -32600;

#[derive(Debug, PartialEq)]
pub struct Failure {
    code: i64,
    pub message: String,
}

impl Failure {
    pub fn not_delivered(message: impl Into<String>) -> Self {
        Self::new(NOT_DELIVERED, message)
    }

    pub fn no_answer(message: impl Into<String>) -> Self {
        Self::new(NO_ANSWER, message)
    }

    pub fn parse_error(message: impl Into<String>) -> Self {
        Self::new(PARSE_ERROR, message)
    }

    pub fn invalid_request(message: impl Into<String>) -> Self {
        Self::new(INVALID_REQUEST, message)
    }

    fn new(code: i64, message: impl Into<String>) -> Self {
        Self {
            code,
            message: message.into(),
        }
    }

    /// The JSON-RPC error for the request `id`. MCP leaves the ID out when it
    /// could not be read. `data.source` tells this error from T1000's own.
    pub fn to_line(&self, id: Option<&Value>) -> String {
        let mut line = json!({
            "jsonrpc": "2.0",
            "error": {
                "code": self.code,
                "message": self.message,
                "data": {"source": env!("CARGO_PKG_NAME")},
            },
        });
        if let Some(id) = id {
            line["id"] = id.clone();
        }
        line.to_string()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn error_carries_the_request_id_and_its_source() {
        let line = Failure::not_delivered("down").to_line(Some(&json!("a")));
        let error: Value = serde_json::from_str(&line).unwrap();
        assert_eq!(error["jsonrpc"], "2.0");
        assert_eq!(error["id"], "a");
        assert_eq!(error["error"]["message"], "down");
        assert_eq!(error["error"]["data"]["source"], "t1000-mcp-stdio");
    }

    #[test]
    fn error_without_a_readable_id_has_none() {
        let line = Failure::parse_error("bad").to_line(None);
        let error: Value = serde_json::from_str(&line).unwrap();
        assert!(error.get("id").is_none());
        assert_eq!(error["error"]["code"], -32700);
    }
}
