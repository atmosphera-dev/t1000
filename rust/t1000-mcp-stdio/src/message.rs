// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Reads JSON-RPC messages just far enough to relay them.

use serde_json::Value;

use crate::failure::Failure;

/// The parts of a request or notification that HTTP headers repeat.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Call {
    pub method: String,
    /// What the call is about: a tool, prompt, resource or task.
    pub name: Option<String>,
    /// The protocol version, which every message names since 2026-07-28.
    pub version: Option<String>,
    /// The client's `name/version`. Only `initialize` says it here; since
    /// 2026-07-28 the service finds it in every message.
    pub client: Option<String>,
}

#[derive(Debug, PartialEq)]
pub enum Message {
    Request {
        id: Value,
        call: Call,
    },
    Notification {
        call: Call,
        /// The request that a `notifications/cancelled` names.
        cancels: Option<Value>,
    },
    /// The client's answer to a request from the service.
    Response,
}

/// Sorts one line from the client. An error comes with the ID to answer to.
pub fn read_client_message(line: &[u8]) -> Result<Message, (Failure, Option<Value>)> {
    let message: Value = serde_json::from_slice(line)
        .map_err(|error| (Failure::parse_error(format!("Invalid JSON: {error}")), None))?;
    let id = message.get("id").filter(|id| is_request_id(id)).cloned();
    if !message.is_object() {
        let failure = Failure::invalid_request("A message must be one JSON object");
        return Err((failure, None));
    }
    if message.get("jsonrpc").and_then(Value::as_str) != Some("2.0") {
        let failure = Failure::invalid_request("A message must have \"jsonrpc\": \"2.0\"");
        return Err((failure, id));
    }
    let Some(method) = message.get("method").and_then(Value::as_str) else {
        if id.is_some() && (message.get("result").is_some() || message.get("error").is_some()) {
            return Ok(Message::Response);
        }
        return Err((Failure::invalid_request("The message has no method"), id));
    };
    let params = message.get("params");
    let call = Call {
        method: method.to_owned(),
        name: named_target(method, params),
        version: declared_version(params),
        client: introduced_client(method, params),
    };
    match id {
        Some(id) => Ok(Message::Request { id, call }),
        None if message.get("id").is_some() => {
            let failure = Failure::invalid_request("A request ID must be a string or a number");
            Err((failure, None))
        }
        None => Ok(Message::Notification {
            cancels: cancelled_request(method, params),
            call,
        }),
    }
}

fn is_request_id(id: &Value) -> bool {
    id.is_string() || id.is_number()
}

/// The value of the `Mcp-Name` header. The task methods are from the Tasks
/// extension, the others from the core protocol.
fn named_target(method: &str, params: Option<&Value>) -> Option<String> {
    let key = match method {
        "tools/call" | "prompts/get" => "name",
        "resources/read" => "uri",
        "tasks/get" | "tasks/update" | "tasks/cancel" => "taskId",
        _ => return None,
    };
    Some(params?.get(key)?.as_str()?.to_owned())
}

fn declared_version(params: Option<&Value>) -> Option<String> {
    let version = params?
        .get("_meta")?
        .get("io.modelcontextprotocol/protocolVersion")?;
    Some(version.as_str()?.to_owned())
}

fn introduced_client(method: &str, params: Option<&Value>) -> Option<String> {
    if method != "initialize" {
        return None;
    }
    let client = params?.get("clientInfo")?;
    let text = |key: &str| client.get(key).and_then(Value::as_str);
    Some(format!(
        "{}/{}",
        text("name")?,
        text("version").unwrap_or("0")
    ))
}

fn cancelled_request(method: &str, params: Option<&Value>) -> Option<Value> {
    if method != "notifications/cancelled" {
        return None;
    }
    params?.get("requestId").cloned()
}

/// A message from the service, as the one line the client gets.
#[derive(Debug, PartialEq)]
pub struct ServiceMessage {
    pub line: String,
    content: Value,
}

impl ServiceMessage {
    /// Returns nothing if the text is not a JSON object.
    pub fn read(text: &[u8]) -> Option<Self> {
        let content: Value = serde_json::from_slice(text).ok()?;
        let line = single_line(std::str::from_utf8(text).ok()?);
        content.is_object().then_some(Self { line, content })
    }

    pub fn answers(&self, id: &Value) -> bool {
        self.content.get("method").is_none() && self.content.get("id") == Some(id)
    }

    /// The error of a refused request. Some of them come without the ID, and
    /// the client could not tell what they are about.
    pub fn into_error_for(mut self, id: &Value) -> Option<Self> {
        self.content.get("error")?;
        if self.answers(id) {
            return Some(self);
        }
        if self.content.get("id").is_some_and(|other| !other.is_null()) {
            return None;
        }
        self.content["id"] = id.clone();
        self.line = self.content.to_string();
        Some(self)
    }

    /// The version the answer to `initialize` settles on.
    pub fn negotiated_version(&self) -> Option<&str> {
        self.content.get("result")?.get("protocolVersion")?.as_str()
    }
}

/// In valid JSON, line breaks only occur between tokens.
fn single_line(json: &str) -> String {
    json.replace(['\n', '\r'], " ")
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn read(mut message: Value) -> Result<Message, (Failure, Option<Value>)> {
        message["jsonrpc"] = json!("2.0");
        read_client_message(message.to_string().as_bytes())
    }

    fn call_of(message: Value) -> Call {
        match read(message) {
            Ok(Message::Request { call, .. } | Message::Notification { call, .. }) => call,
            other => panic!("not a call: {other:?}"),
        }
    }

    #[test]
    fn request_with_the_version_in_its_metadata() {
        let message = json!({"id": 7, "method": "tools/call", "params": {
            "name": "open", "_meta": {"io.modelcontextprotocol/protocolVersion": "2026-07-28"}}});
        assert_eq!(
            read(message),
            Ok(Message::Request {
                id: json!(7),
                call: Call {
                    method: "tools/call".into(),
                    name: Some("open".into()),
                    version: Some("2026-07-28".into()),
                    client: None,
                },
            })
        );
    }

    #[test]
    fn name_comes_from_the_field_the_method_uses() {
        let target = |method: &str| {
            call_of(json!({"id": 1, "method": method,
                "params": {"name": "n", "uri": "u", "taskId": "t"}}))
            .name
        };
        assert_eq!(target("tools/call").as_deref(), Some("n"));
        assert_eq!(target("prompts/get").as_deref(), Some("n"));
        assert_eq!(target("resources/read").as_deref(), Some("u"));
        assert_eq!(target("tasks/get").as_deref(), Some("t"));
        assert_eq!(target("tasks/update").as_deref(), Some("t"));
        assert_eq!(target("tasks/cancel").as_deref(), Some("t"));
        assert_eq!(target("tools/list"), None);
    }

    #[test]
    fn initialize_introduces_the_client() {
        let client = |method: &str, info: Value| {
            call_of(json!({"id": 1, "method": method, "params": {"clientInfo": info}})).client
        };
        let info = json!({"name": "Agent One", "version": "2.1"});
        let introduced = client("initialize", info.clone());
        assert_eq!(introduced.as_deref(), Some("Agent One/2.1"));
        assert_eq!(client("tools/call", info), None);
        let nameless = client("initialize", json!({"version": "2.1"}));
        assert_eq!(nameless, None);
        let odd = client("initialize", json!({"name": "a", "version": 2}));
        assert_eq!(odd.as_deref(), Some("a/0"));
    }

    #[test]
    fn missing_or_odd_params_are_left_to_the_service() {
        for params in [json!(null), json!([1]), json!({"name": 5, "_meta": "x"})] {
            let call = call_of(json!({"id": 1, "method": "tools/call", "params": params}));
            assert_eq!((call.name, call.version), (None, None));
        }
    }

    #[test]
    fn cancellation_names_its_request() {
        let message = json!({"method": "notifications/cancelled", "params": {"requestId": "x"}});
        let Ok(Message::Notification { cancels, .. }) = read(message) else {
            panic!("not a notification");
        };
        assert_eq!(cancels, Some(json!("x")));
        let message = json!({"method": "notifications/other", "params": {"requestId": "x"}});
        let Ok(Message::Notification { cancels, .. }) = read(message) else {
            panic!("not a notification");
        };
        assert_eq!(cancels, None);
    }

    #[test]
    fn answers_of_the_client_are_responses() {
        assert_eq!(read(json!({"id": 1, "result": {}})), Ok(Message::Response));
        assert_eq!(read(json!({"id": 1, "error": {}})), Ok(Message::Response));
    }

    #[test]
    fn invalid_messages_are_errors_with_the_id_if_there_is_one() {
        let code = |line: &[u8]| {
            let (failure, id) = read_client_message(line).unwrap_err();
            let error: Value = serde_json::from_str(&failure.to_line(id.as_ref())).unwrap();
            (error["error"]["code"].as_i64().unwrap(), id)
        };
        assert_eq!(code(b"{\"id\": 1, \"meth"), (-32700, None));
        assert_eq!(code(b"\"\xff\""), (-32700, None));
        assert_eq!(code(b"[]"), (-32600, None));
        assert_eq!(
            code(br#"{"jsonrpc": "2.0", "id": 1}"#),
            (-32600, Some(json!(1)))
        );
        assert_eq!(
            code(br#"{"jsonrpc": "2.0", "id": null, "method": "m"}"#),
            (-32600, None)
        );
    }

    #[test]
    fn messages_of_another_json_rpc_version_are_refused() {
        for version in ["", r#""jsonrpc": "1.0","#, r#""jsonrpc": 2.0,"#] {
            let cancellation = r#""method": "notifications/cancelled", "params": {"requestId": 7}"#;
            let line = format!("{{{version} {cancellation}}}");
            let (_, id) = read_client_message(line.as_bytes()).unwrap_err();
            assert_eq!(id, None);
        }
        let (_, id) = read_client_message(br#"{"id": 7, "method": "ping"}"#).unwrap_err();
        assert_eq!(id, Some(json!(7)));
    }

    fn service_message(text: &str) -> ServiceMessage {
        ServiceMessage::read(text.as_bytes()).unwrap()
    }

    #[test]
    fn service_message_becomes_one_line_and_is_otherwise_unchanged() {
        let message = service_message("{\n  \"id\": 1,\r\n  \"result\": \"a\\nb 1.50\"\n}");
        assert_eq!(
            message.line,
            "{   \"id\": 1,    \"result\": \"a\\nb 1.50\" }"
        );
        assert!(ServiceMessage::read(b"nonsense").is_none());
        assert!(ServiceMessage::read(b"[1]").is_none());
    }

    #[test]
    fn only_a_response_with_the_same_id_answers_a_request() {
        assert!(service_message(r#"{"id": 1, "result": {}}"#).answers(&json!(1)));
        assert!(!service_message(r#"{"id": "1", "result": {}}"#).answers(&json!(1)));
        assert!(!service_message(r#"{"id": 1, "method": "ping"}"#).answers(&json!(1)));
        assert!(!service_message(r#"{"method": "notifications/progress"}"#).answers(&json!(1)));
    }

    #[test]
    fn refusal_without_an_id_gets_the_one_of_the_request() {
        let message = service_message(r#"{"error": {"code": 5}}"#);
        let line = message.into_error_for(&json!(3)).unwrap().line;
        let error: Value = serde_json::from_str(&line).unwrap();
        assert_eq!(error, json!({"id": 3, "error": {"code": 5}}));
        let own = r#"{"id": 3, "error": {}}"#;
        let message = service_message(own).into_error_for(&json!(3));
        assert_eq!(message.unwrap().line, own);
        let other = service_message(r#"{"id": 4, "error": {}}"#);
        assert_eq!(other.into_error_for(&json!(3)), None);
        let no_error = service_message(r#"{"status": "bad"}"#);
        assert_eq!(no_error.into_error_for(&json!(3)), None);
    }

    #[test]
    fn negotiated_version_is_in_the_answer_to_initialize() {
        let answer = r#"{"id": 0, "result": {"protocolVersion": "2025-11-25"}}"#;
        assert_eq!(
            service_message(answer).negotiated_version(),
            Some("2025-11-25")
        );
        assert_eq!(
            service_message(r#"{"id": 0, "error": {}}"#).negotiated_version(),
            None
        );
    }
}
