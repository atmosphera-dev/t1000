// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! An MCP client that starts `t1000-mcp-stdio` and speaks with it.

use std::{ffi::OsStr, path::Path, process::Stdio};

use serde_json::{Value, json};
use tokio::{
    io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader, Lines},
    process::{Child, ChildStderr, ChildStdin, ChildStdout, Command},
    time::timeout,
};

use super::PATIENCE;

pub struct Client {
    process: Child,
    input: Option<ChildStdin>,
    output: Lines<BufReader<ChildStdout>>,
    errors: ChildStderr,
}

/// What is left when the program has ended.
pub struct Ending {
    pub messages: Vec<Value>,
    pub exit_code: Option<i32>,
    pub errors: String,
}

impl Client {
    pub fn start(runtime_directory: &Path) -> Self {
        Self::start_with(runtime_directory, [""; 0])
    }

    pub fn start_with(
        runtime_directory: &Path,
        arguments: impl IntoIterator<Item = impl AsRef<OsStr>>,
    ) -> Self {
        let mut process = Command::new(env!("CARGO_BIN_EXE_t1000-mcp-stdio"))
            .args(arguments)
            .env("XDG_RUNTIME_DIR", runtime_directory)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .kill_on_drop(true)
            .spawn()
            .unwrap();
        Self {
            input: process.stdin.take(),
            output: BufReader::new(process.stdout.take().unwrap()).lines(),
            errors: process.stderr.take().unwrap(),
            process,
        }
    }

    pub async fn send(&mut self, message: Value) {
        self.send_text(&format!("{message}\n")).await;
    }

    pub async fn send_text(&mut self, text: &str) {
        let input = self.input.as_mut().unwrap();
        input.write_all(text.as_bytes()).await.unwrap();
    }

    /// The next line, which has to be one JSON object.
    pub async fn receive(&mut self) -> Value {
        let line = timeout(PATIENCE, self.output.next_line()).await;
        let line = line.expect("no message came").unwrap();
        parse_line(&line.expect("the output ended"))
    }

    /// Shakes hands, as clients up to 2025-11-25 do.
    pub async fn initialize(&mut self) {
        self.send(initialize("init")).await;
        let answer = self.receive().await;
        assert_eq!(answer["id"], "init", "{answer}");
        assert_eq!(answer["result"]["protocolVersion"], "2025-11-25");
        self.send(notification("notifications/initialized")).await;
    }

    pub fn close_input(&mut self) {
        self.input = None;
    }

    pub async fn kill(mut self) {
        self.process.kill().await.unwrap();
    }

    pub fn close_output(self) -> (ChildStdin, Child, ChildStderr) {
        (self.input.unwrap(), self.process, self.errors)
    }

    /// Closes the input and waits for the program to end.
    pub async fn finish(mut self) -> Ending {
        self.close_input();
        let ending = async {
            let mut messages = Vec::new();
            while let Some(line) = self.output.next_line().await.unwrap() {
                messages.push(parse_line(&line));
            }
            let mut errors = String::new();
            self.errors.read_to_string(&mut errors).await.unwrap();
            Ending {
                messages,
                exit_code: self.process.wait().await.unwrap().code(),
                errors,
            }
        };
        timeout(PATIENCE, ending).await.expect("it did not end")
    }
}

fn parse_line(line: &str) -> Value {
    let message: Value = serde_json::from_str(line).expect("a line is not JSON");
    assert!(message.is_object(), "{message}");
    message
}

/// A request of protocol version 2026-07-28.
pub fn request(id: impl Into<Value>, method: &str, mut params: Value) -> Value {
    params["_meta"]["io.modelcontextprotocol/protocolVersion"] = json!("2026-07-28");
    params["_meta"]["io.modelcontextprotocol/clientInfo"] = json!({"name": "test", "version": "1"});
    params["_meta"]["io.modelcontextprotocol/clientCapabilities"] = json!({});
    json!({"jsonrpc": "2.0", "id": id.into(), "method": method, "params": params})
}

pub fn tool_call(id: impl Into<Value>, tool: &str) -> Value {
    request(id, "tools/call", json!({"name": tool}))
}

pub fn initialize(id: impl Into<Value>) -> Value {
    json!({"jsonrpc": "2.0", "id": id.into(), "method": "initialize", "params": {
        "protocolVersion": "2025-11-25",
        "capabilities": {},
        "clientInfo": {"name": "test", "version": "1"},
    }})
}

pub fn notification(method: &str) -> Value {
    json!({"jsonrpc": "2.0", "method": method})
}

/// A tool call as clients up to 2025-11-25 send it, without the version.
pub fn older_tool_call(id: impl Into<Value>, tool: &str) -> Value {
    json!({"jsonrpc": "2.0", "id": id.into(), "method": "tools/call",
        "params": {"name": tool, "_meta": {"progressToken": "p"}}})
}

pub fn cancellation(id: impl Into<Value>) -> Value {
    json!({"jsonrpc": "2.0", "method": "notifications/cancelled",
        "params": {"requestId": id.into()}})
}

/// The text a tool returned to the request `id`.
#[track_caller]
pub fn tool_text(message: &Value, id: impl Into<Value>) -> &str {
    assert_eq!(message["id"], id.into(), "{message}");
    let text = message["result"]["content"][0]["text"].as_str();
    text.unwrap_or_else(|| panic!("no tool result: {message}"))
}

#[track_caller]
pub fn error_text(message: &Value, id: impl Into<Value>) -> &str {
    assert_eq!(message["id"], id.into(), "{message}");
    assert_eq!(message["error"]["data"]["source"], "t1000-mcp-stdio");
    message["error"]["message"].as_str().unwrap()
}
