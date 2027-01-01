// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The server with real MCP clients, and a core that the test plays.

use std::{collections::HashMap, sync::mpsc, thread};

use axum::http::{HeaderName, HeaderValue};
use rmcp::{
    RoleClient, ServiceError,
    model::{
        CallToolResult, ClientCapabilities, ClientConfig, ClientRequest, ProtocolVersion, Request,
    },
    service::{ClientLifecycleMode, ClientServiceExt, PeerRequestOptions, RunningService},
    transport::{
        StreamableHttpClientTransport, streamable_http_client::StreamableHttpClientTransportConfig,
    },
};
use serde_json::json;
use tokio::{
    io::{AsyncReadExt, AsyncWriteExt},
    net::TcpStream,
};

use super::*;
use crate::core::Done;

const TOKEN: &str = "s3cret";
/// The number of every call.
const HELD: u64 = 42;
/// How long to wait for something that is bound to happen.
const PATIENCE: Duration = Duration::from_secs(60);

type Client = RunningService<RoleClient, ClientConfig>;

/// Offers `test.echo`, which returns who calls it with what, `test.hold`, which
/// hands its completion to the test, `test.fail`, and from the second list on
/// `test.late`.
struct TestCore {
    held: mpsc::Sender<Done>,
    cancelled: mpsc::Sender<u64>,
    left: mpsc::Sender<String>,
    lists: Mutex<u32>,
}

impl TestCore {
    fn commands(&self) -> String {
        let mut lists = self.lists.lock().unwrap();
        *lists += 1;
        let mut names = vec!["test.echo", "test.fail", "test.hold"];
        if *lists > 1 {
            names.push("test.late");
        }
        let commands: Vec<_> = names
            .iter()
            .map(|name| {
                json!({"name": name, "description": format!("Is {name}."), "audience": "agent",
                    "schema": {"type": "object", "properties": {}}})
            })
            .chain([
                json!({"name": "page.click", "description": "Click.", "audience": "agent",
                    "schema": {"type": "object", "properties": {
                        "tab": {"type": "string"}, "x": {"type": "integer"}, "y": {"type": "integer"}
                    }, "required": ["tab", "x", "y"], "additionalProperties": false}}),
                json!({"name": "test.person", "description": "", "schema": {},
                "audience": "person"}),
            ])
            .collect();
        json!({"commands": commands}).to_string()
    }
}

impl Core for TestCore {
    fn call(
        &self,
        caller: Option<&Caller>,
        command: &str,
        parameters: &str,
        done: Done,
    ) -> Option<u64> {
        match command {
            "command.list" => {
                assert!(caller.is_none());
                done(Ok(&self.commands()));
            }
            "test.echo" | "test.late" | "page.click" => {
                let caller = caller.unwrap();
                assert_eq!(caller.kind, CallerKind::Agent);
                let parameters: Value = serde_json::from_str(parameters).unwrap();
                if command == "page.click" && parameters["x"] == "bad" {
                    done(Err(
                        r#"{"code":"bad-parameters","message":"The parameter \"x\" must be an integer."}"#,
                    ));
                    return Some(HELD);
                }
                let echo = json!({"caller": caller.label, "parameters": parameters});
                done(Ok(&echo.to_string()));
            }
            "test.fail" => done(Err(r#"{"code":"no-disk","message":"Use test.echo."}"#)),
            "test.hold" => self.held.send(done).unwrap(),
            "caller.leave" => {
                self.left.send(caller.unwrap().label.clone()).unwrap();
                done(Ok("{}"));
            }
            other => panic!("{other} was called"),
        }
        Some(HELD)
    }

    fn cancel(&self, call: u64) {
        self.cancelled.send(call).unwrap();
    }
}

struct Fixture {
    server: Server,
    held: mpsc::Receiver<Done>,
    cancelled: mpsc::Receiver<u64>,
    left: mpsc::Receiver<String>,
}

impl Fixture {
    fn start() -> Self {
        Self::start_with(&Settings::default())
    }

    fn start_with(settings: &Settings) -> Self {
        let (sender, held) = mpsc::channel();
        let (cancel_sender, cancelled) = mpsc::channel();
        let (left_sender, left) = mpsc::channel();
        let core = TestCore {
            held: sender,
            cancelled: cancel_sender,
            left: left_sender,
            lists: Mutex::new(0),
        };
        let server = Server::start(core, settings, TOKEN.to_owned()).unwrap();
        Self {
            server,
            held,
            cancelled,
            left,
        }
    }

    /// Says for the client `id` that it is there, until the stream is dropped.
    async fn stay(&self, id: &str) -> TcpStream {
        let mut stream = TcpStream::connect(self.address()).await.unwrap();
        let request = format!(
            "GET {PRESENCE_PATH} HTTP/1.1\r\nHost: localhost\r\n{id}\
             Authorization: Bearer {TOKEN}\r\n\r\n"
        );
        stream.write_all(request.as_bytes()).await.unwrap();
        stream
    }

    fn address(&self) -> String {
        let url = self.server.url();
        let address = url.strip_prefix("http://").unwrap();
        address.strip_suffix(PATH).unwrap().to_owned()
    }

    /// Sends a request to list the tools, and returns the status line and the rest.
    async fn post(&self, headers: &str) -> (String, String) {
        let body = json!({"jsonrpc": "2.0", "id": 1, "method": "tools/list"}).to_string();
        let request = format!(
            "POST {PATH} HTTP/1.1\r\nConnection: close\r\nContent-Type: application/json\r\n\
             Accept: application/json, text/event-stream\r\nContent-Length: {}\r\n{headers}\r\n\
             {body}",
            body.len()
        );
        let mut stream = TcpStream::connect(self.address()).await.unwrap();
        stream.write_all(request.as_bytes()).await.unwrap();
        let mut answer = String::new();
        let reading = stream.read_to_string(&mut answer);
        timeout(PATIENCE, reading).await.unwrap().unwrap();
        let (status, rest) = answer.split_once("\r\n").unwrap();
        (status.to_owned(), rest.to_owned())
    }
}

/// Runs the client side. The server has threads of its own.
fn run_client(test: impl Future<Output = ()>) {
    let runtime = Builder::new_current_thread().enable_all().build().unwrap();
    runtime.block_on(async { timeout(PATIENCE, test).await.expect("the test hangs") });
}

fn current() -> ClientLifecycleMode {
    ClientLifecycleMode::Discover {
        preferred_versions: vec![ProtocolVersion::V_2026_07_28],
    }
}

async fn connect(url: &str, name: &str, lifecycle: ClientLifecycleMode) -> Client {
    connect_with(url, name, lifecycle, None).await
}

async fn connect_with(
    url: &str,
    name: &str,
    lifecycle: ClientLifecycleMode,
    id: Option<&'static str>,
) -> Client {
    let mut headers = HashMap::from([(
        HeaderName::from_static("user-agent"),
        HeaderValue::from_str(&format!("{name}/1.0 (test)")).unwrap(),
    )]);
    headers.extend(id.map(|id| {
        let name = HeaderName::from_static("t1000-client-id");
        (name, HeaderValue::from_static(id))
    }));
    let transport = StreamableHttpClientTransport::from_config(
        StreamableHttpClientTransportConfig::with_uri(url)
            .auth_header(TOKEN)
            .custom_headers(headers),
    );
    ClientConfig::new(
        ClientCapabilities::default(),
        Implementation::new(name, "1.0"),
    )
    .serve_with_lifecycle(transport, lifecycle)
    .await
    .unwrap()
}

async fn call(client: &Client, tool: &str) -> Result<CallToolResult, ServiceError> {
    let arguments = json!({"a": 1}).as_object().unwrap().clone();
    client
        .call_tool(CallToolRequestParams::new(tool.to_owned()).with_arguments(arguments))
        .await
}

/// Lets the client go on while it waits.
async fn arrival<T>(receiver: &mpsc::Receiver<T>) -> T {
    loop {
        if let Ok(value) = receiver.try_recv() {
            return value;
        }
        tokio::time::sleep(Duration::from_millis(5)).await;
    }
}

fn text(result: &CallToolResult) -> &str {
    &result.content[0].as_text().unwrap().text
}

/// What `test_echo` says about who called.
fn caller_in(echo: &CallToolResult) -> &str {
    let content = echo.structured_content.as_ref().unwrap();
    content["caller"].as_str().unwrap()
}

#[test]
fn clients_of_both_protocols_use_the_tools() {
    let fixture = Fixture::start();
    run_client(async {
        for lifecycle in [current(), ClientLifecycleMode::Initialize] {
            let client = connect(fixture.server.url(), "Agent One", lifecycle).await;
            let info = client.peer_info().unwrap();
            assert_eq!(info.server_info.as_ref().unwrap().name, "t1000");
            assert_eq!(info.instructions.as_deref(), Some(INSTRUCTIONS));
            let tools = client.list_all_tools().await.unwrap();
            let echo = tools.iter().find(|tool| tool.name == "test_echo").unwrap();
            assert_eq!(echo.description.as_deref(), Some("Is test_echo."));
            assert!(tools.iter().all(|tool| tool.name != "test_person"));
            let result = call(&client, "test_echo").await.unwrap();
            assert_eq!(
                result.structured_content,
                Some(json!({"caller": "Agent One #1", "parameters": {"a": 1}}))
            );
            let error = call(&client, "test_fail").await.unwrap();
            assert_eq!(error.is_error, Some(true));
            assert_eq!(text(&error), "Use test_echo. (error: no-disk)");
        }
    });
    fixture.server.stop();
}

#[test]
fn tools_that_come_later_are_found() {
    let fixture = Fixture::start();
    run_client(async {
        let client = connect(fixture.server.url(), "a", current()).await;
        assert_eq!(client.list_all_tools().await.unwrap().len(), 4);
        // Not in the first list, so the plugin looks again.
        call(&client, "test_late").await.unwrap();
        for unknown in ["test_person", "test.echo", "no_such"] {
            let error = call(&client, unknown).await.unwrap_err();
            let message = error.to_string();
            assert!(
                message.contains(&format!("no tool \"{unknown}\"")),
                "{message}"
            );
        }
    });
    fixture.server.stop();
}

#[test]
fn calls_run_at_the_same_time() {
    let fixture = Fixture::start();
    run_client(async {
        let one = connect(fixture.server.url(), "one", current()).await;
        let two = connect(fixture.server.url(), "two", current()).await;
        let answer = async {
            let echo = call(&two, "test_echo").await.unwrap();
            assert!(caller_in(&echo).starts_with("two #"));
            let echo = call(&one, "test_echo").await.unwrap();
            assert!(caller_in(&echo).starts_with("one #"));
            fixture.held.recv_timeout(PATIENCE).unwrap()(Ok("{}"));
        };
        let (held, ()) = tokio::join!(call(&one, "test_hold"), answer);
        assert_eq!(text(&held.unwrap()), "Done.");
    });
    fixture.server.stop();
}

#[test]
fn call_that_the_client_gives_up_is_cancelled() {
    let fixture = Fixture::start();
    run_client(async {
        // One client says so, the other is just gone.
        for says_so in [true, false] {
            let client = connect(fixture.server.url(), "a", current()).await;
            let peer = client.peer().clone();
            let request = CallToolRequestParams::new("test_hold");
            let sent = peer
                .send_cancellable_request(
                    ClientRequest::CallToolRequest(Request::new(request)),
                    PeerRequestOptions::no_options(),
                )
                .await
                .unwrap();
            let _done = arrival(&fixture.held).await;
            if says_so {
                sent.cancel(Some("no more".to_owned())).await.unwrap();
            } else {
                drop(client.cancel().await);
            }
            assert_eq!(arrival(&fixture.cancelled).await, HELD);
        }
    });
    fixture.server.stop();
}

async fn read_some(stream: &mut TcpStream) -> String {
    let mut buffer = [0; 1000];
    let count = timeout(PATIENCE, stream.read(&mut buffer)).await;
    String::from_utf8_lossy(&buffer[..count.unwrap().unwrap()]).into_owned()
}

#[test]
fn t1000_hears_when_a_client_is_gone() {
    let fixture = Fixture::start();
    run_client(async {
        let mut one = fixture.stay("t1000-client-id: x\r\n").await;
        assert!(read_some(&mut one).await.contains("200"));
        let client = connect_with(fixture.server.url(), "a", current(), Some("x")).await;
        let echo = call(&client, "test_echo").await.unwrap();
        assert_eq!(caller_in(&echo), "a #1");
        assert!(fixture.left.try_recv().is_err(), "it is still there");
        drop(one);
        assert_eq!(arrival(&fixture.left).await, "a #1");

        let mut nobody = fixture.stay("").await;
        assert!(read_some(&mut nobody).await.contains("400"));
    });
    fixture.server.stop();
}

#[test]
fn a_client_that_stays_does_not_hold_up_the_end() {
    let fixture = Fixture::start();
    run_client(async {
        let mut client = fixture.stay("t1000-client-id: x\r\n").await;
        assert!(read_some(&mut client).await.contains("200"));
        let caller = connect_with(fixture.server.url(), "a", current(), Some("x")).await;
        call(&caller, "test_echo").await.unwrap();
        let Fixture { server, left, .. } = fixture;
        let stopped = tokio::task::spawn_blocking(move || server.stop());
        let mut rest = Vec::new();
        timeout(PATIENCE, client.read_to_end(&mut rest))
            .await
            .unwrap()
            .unwrap();
        assert!(rest.ends_with(b"0\r\n\r\n"), "the answer came to its end");
        stopped.await.unwrap();
        assert!(left.try_recv().is_err(), "T1000 ends, not the client");
    });
}

#[test]
fn only_requests_with_the_token_get_in() {
    let fixture = Fixture::start();
    run_client(async {
        let host = format!("Host: {}\r\n", fixture.address());
        for wrong in [
            "",
            "Authorization: Bearer wrong\r\n",
            "Authorization: Bearer s3cret2\r\n",
            "Authorization: Bearer \r\n",
            "Authorization: s3cret\r\n",
            "Authorization: Basic s3cret\r\n",
        ] {
            let (status, rest) = fixture.post(&format!("{host}{wrong}")).await;
            assert!(status.contains("401"), "{wrong}: {status}");
            assert!(rest.contains("www-authenticate: Bearer"), "{rest}");
            assert!(rest.contains("mcp.json"), "{rest}");
        }
        let right = format!("{host}Authorization: bearer {TOKEN}\r\n");
        let (status, rest) = fixture.post(&right).await;
        assert!(status.contains("200"), "{status}");
        assert!(rest.contains("test_echo"), "{rest}");
    });
    fixture.server.stop();
}

#[test]
fn web_pages_do_not_get_in() {
    let fixture = Fixture::start_with(&Settings {
        hosts: vec!["box.lan".to_owned()],
        origins: vec!["https://good.example:443".to_owned()],
        ..Settings::default()
    });
    run_client(async {
        for (headers, expected) in [
            ("Host: localhost\r\n", "200"),
            ("Host: box.lan:4000\r\n", "200"),
            ("Host: evil.example\r\n", "403"),
            ("Host: localhost\r\nOrigin: https://good.example\r\n", "200"),
            ("Host: localhost\r\nOrigin: https://evil.example\r\n", "403"),
            ("Host: localhost\r\nOrigin: http://localhost\r\n", "403"),
            ("Host: localhost\r\nOrigin: null\r\n", "403"),
        ] {
            let headers = format!("Authorization: Bearer {TOKEN}\r\n{headers}");
            let (status, _) = fixture.post(&headers).await;
            assert!(status.contains(expected), "{headers}: {status}");
        }
    });
    fixture.server.stop();
}

#[test]
fn stop_lets_the_last_answers_leave() {
    let Fixture { server, held, .. } = Fixture::start();
    run_client(async {
        let url = server.url().to_owned();
        let client = connect(&url, "a", current()).await;
        let stop = async {
            let done = tokio::task::spawn_blocking(move || held.recv_timeout(PATIENCE).unwrap());
            // As T1000 does it: the calls end, then the plugin stops.
            done.await.unwrap()(Err(r#"{"code":"shutting-down","message":"Bye."}"#));
            thread::spawn(move || server.stop())
        };
        let (answer, stopped) = tokio::join!(call(&client, "test_hold"), stop);
        assert_eq!(text(&answer.unwrap()), "Bye. (error: shutting-down)");
        stopped.join().unwrap();
        let address = url.strip_prefix("http://").unwrap().strip_suffix(PATH);
        assert!(TcpStream::connect(address.unwrap()).await.is_err());
    });
}

#[test]
fn stop_does_not_wait_for_a_client_that_stays() {
    let fixture = Fixture::start();
    let address = fixture.address();
    let (connected, wait) = mpsc::channel();
    let client = thread::spawn(move || {
        run_client(async {
            let mut stream = TcpStream::connect(address).await.unwrap();
            // Half a request.
            stream.write_all(b"POST /mcp HTTP/1.1\r\n").await.unwrap();
            connected.send(()).unwrap();
            let mut rest = Vec::new();
            let _ = stream.read_to_end(&mut rest).await;
        });
    });
    wait.recv_timeout(PATIENCE).unwrap();
    fixture.server.stop();
    client.join().unwrap();
}

#[test]
fn server_that_is_dropped_is_gone() {
    // As when T1000 does not start because `mcp.json` cannot be written.
    let fixture = Fixture::start();
    let address = fixture.address();
    let held = fixture.held;
    drop(fixture.server);
    assert!(std::net::TcpStream::connect(address).is_err());
    // The core went with it, so no thread can call T1000 any more.
    assert!(
        held.try_recv()
            .is_err_and(|error| error == mpsc::TryRecvError::Disconnected)
    );
}

#[test]
fn address_that_does_not_work_is_named() {
    let fixture = Fixture::start();
    let port = fixture
        .address()
        .rsplit_once(':')
        .unwrap()
        .1
        .parse()
        .unwrap();
    let (sender, _held) = mpsc::channel();
    let (cancelled, _) = mpsc::channel();
    let core = TestCore {
        held: sender,
        cancelled,
        left: mpsc::channel().0,
        lists: Mutex::new(0),
    };
    let settings = Settings {
        port,
        ..Settings::default()
    };
    let problem = Server::start(core, &settings, TOKEN.to_owned())
        .err()
        .unwrap();
    assert!(
        problem.contains(&format!("127.0.0.1, port {port}")),
        "{problem}"
    );
    assert!(problem.contains("mcp.port"), "{problem}");
    fixture.server.stop();
}

#[test]
fn all_addresses_are_reached_through_loopback() {
    for (address, expected) in [
        ("0.0.0.0:1", "127.0.0.1:1"),
        ("[::]:1", "[::1]:1"),
        ("192.0.2.1:1", "192.0.2.1:1"),
    ] {
        assert_eq!(reachable(address.parse().unwrap()).to_string(), expected);
    }
}

#[test]
fn user_agent_starts_with_the_name() {
    for (agent, expected) in [
        ("claude-code/2.1 (cli)", Some("claude-code")),
        ("Claude Desktop/1", Some("Claude Desktop")),
        ("curl", Some("curl")),
        ("/1", None),
        ("", None),
    ] {
        let headers = HeaderMap::from_iter([(USER_AGENT, HeaderValue::from_static(agent))]);
        assert_eq!(user_agent_name(&headers).as_deref(), expected);
    }
    assert_eq!(user_agent_name(&HeaderMap::new()), None);
}

#[test]
fn instructions_stay_short() {
    assert!(INSTRUCTIONS.lines().count() <= 15);
}

#[test]
fn merged_calls_and_hidden_names_reach_the_same_core() {
    let fixture = Fixture::start();
    run_client(async {
        let client = connect(fixture.server.url(), "mouse", current()).await;
        let listed = client.list_all_tools().await.unwrap();
        assert!(listed.iter().any(|tool| tool.name == "page_mouse"));
        assert!(listed.iter().all(|tool| tool.name != "page_click"));
        for name in ["page_mouse", "page_click"] {
            let mut arguments = json!({"tab": "t", "x": 1, "y": 2})
                .as_object()
                .unwrap()
                .clone();
            if name == "page_mouse" {
                arguments.insert("action".to_owned(), "click".into());
            }
            let result = client
                .call_tool(CallToolRequestParams::new(name).with_arguments(arguments))
                .await
                .unwrap();
            assert_eq!(
                result.structured_content.unwrap()["parameters"],
                json!({"tab": "t", "x": 1, "y": 2})
            );
        }
        let arguments = json!({"action": "click", "tab": "t", "x": 1})
            .as_object()
            .unwrap()
            .clone();
        let result = client
            .call_tool(CallToolRequestParams::new("page_mouse").with_arguments(arguments))
            .await
            .unwrap();
        assert_eq!(result.is_error, Some(true));
        assert_eq!(
            text(&result),
            "page_mouse \"click\" needs y. (error: bad-parameters)"
        );
    });
    fixture.server.stop();
}

#[test]
fn native_validation_errors_keep_the_selected_action() {
    let fixture = Fixture::start();
    run_client(async {
        let client = connect(fixture.server.url(), "bad mouse", current()).await;
        let arguments = json!({"action": "click", "tab": "t", "x": "bad", "y": 2})
            .as_object()
            .unwrap()
            .clone();
        let result = client
            .call_tool(CallToolRequestParams::new("page_mouse").with_arguments(arguments))
            .await
            .unwrap();
        assert_eq!(result.is_error, Some(true));
        assert_eq!(
            text(&result),
            "page_mouse \"click\": The parameter \"x\" must be an integer. (error: bad-parameters)"
        );
    });
    fixture.server.stop();
}

#[test]
fn action_context_does_not_change_non_validation_errors() {
    for code in ["unknown-tab", "not-in-control", "failed"] {
        let error = CommandError {
            code: code.to_owned(),
            message: "Original.".to_owned(),
            details: Some(json!({"field": "tab"})),
            events: Some(json!([])),
        };
        let error = in_action_context(error, Some("page_mouse \"click\""));
        assert_eq!(error.message, "Original.");
        assert_eq!(error.code, code);
        assert_eq!(error.details, Some(json!({"field": "tab"})));
        assert_eq!(error.events, Some(json!([])));
    }
}
