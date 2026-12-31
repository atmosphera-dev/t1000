// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Runs the program between a client on stdio and a small MCP service.

mod support;

use std::{fs, os::unix::fs::PermissionsExt};

use serde_json::{Value, json};
use support::{
    PATIENCE,
    client::{
        Client, cancellation, error_text, initialize, notification, older_tool_call, request,
        tool_call, tool_text,
    },
    service::{LARGE_RESULT_BYTES, Service, Style, published_file},
};
use tempfile::TempDir;
use tokio::time::timeout;

const NOT_RUNNING: &str = "T1000 is not running. Start it with `t1000 serve`.";

async fn started() -> (TempDir, Service, Client) {
    started_with(Style::Streams).await
}

async fn started_with(style: Style) -> (TempDir, Service, Client) {
    let directory = TempDir::new().unwrap();
    let service = Service::start_with("secret", style).await;
    service.publish(directory.path());
    let client = Client::start(directory.path());
    (directory, service, client)
}

/// The progress messages of the tool "progress", and its result.
async fn receive_progress(client: &mut Client, id: i64) {
    for step in 1..=3 {
        let message = client.receive().await;
        assert_eq!(message["method"], "notifications/progress", "{message}");
        assert_eq!(message["params"]["progressToken"], "p");
        assert_eq!(message["params"]["progress"].as_f64(), Some(step.into()));
    }
    assert_eq!(tool_text(&client.receive().await, id), "done");
}

#[tokio::test]
async fn client_discovers_and_calls_a_tool() {
    let (_directory, service, mut client) = started().await;
    client.send(request(0, "server/discover", json!({}))).await;
    let discovered = client.receive().await;
    let versions = discovered["result"]["supportedVersions"].as_array();
    assert!(versions.unwrap().contains(&json!("2026-07-28")));
    client.send(tool_call("a", "open")).await;
    assert_eq!(tool_text(&client.receive().await, "a"), "called open");
    let ending = client.finish().await;
    assert_eq!(ending.exit_code, Some(0));
    assert!(ending.messages.is_empty());
    assert_eq!(ending.errors, "");
    assert_eq!(service.journal.count("tools/call as 2026-07-28"), 1);
}

#[tokio::test]
async fn older_client_works_across_a_restart_of_the_service() {
    let (directory, first, mut client) = started().await;
    client.initialize().await;
    first.journal.wait_for("POST 202").await;
    client.send(older_tool_call(1, "progress")).await;
    receive_progress(&mut client, 1).await;
    client.send(older_tool_call(2, "wait")).await;
    first.journal.wait_for("waiting").await;
    client.send(cancellation(2)).await;
    first.journal.wait_for("cancelled").await;
    // The stream of this call is open already when the service ends.
    client.send(older_tool_call(3, "wait")).await;
    first.journal.wait_for_count("waiting", 2).await;
    first.stop(directory.path());
    let answer = client.receive().await;
    let error = error_text(&answer, 3);
    assert!(error.contains("may have carried out"), "{error}");

    let second = Service::start("two").await;
    second.publish(directory.path());
    client.send(older_tool_call(4, "progress")).await;
    receive_progress(&mut client, 4).await;
    assert_eq!(second.journal.count("tools/call as 2025-11-25"), 1);
    assert_eq!(second.journal.count("initialize as -"), 0);
    let ending = client.finish().await;
    assert_eq!(ending.exit_code, Some(0));
    assert!(ending.messages.is_empty(), "{:?}", ending.messages);
    assert_eq!(ending.errors, "");
}

#[tokio::test]
async fn service_knows_when_the_client_is_gone() {
    let (directory, first, client) = started().await;
    first.journal.wait_for("client is there").await;
    first.stop(directory.path());
    let second = Service::start("two").await;
    second.publish(directory.path());
    second.journal.wait_for("client is there").await;
    assert_eq!(second.journal.count("client is gone"), 0);
    client.finish().await;
    second.journal.wait_for("client is gone").await;

    // One that is killed cannot say goodbye.
    let client = Client::start(directory.path());
    second.journal.wait_for_count("client is there", 2).await;
    client.kill().await;
    second.journal.wait_for_count("client is gone", 2).await;
}

#[tokio::test]
async fn service_with_sessions_is_refused() {
    let (_directory, _service, mut client) = started_with(Style::Sessions).await;
    client.send(initialize(1)).await;
    let answer = client.receive().await;
    let error = error_text(&answer, 1);
    assert!(error.contains("works with T1000 only"), "{error}");
}

#[tokio::test]
async fn no_message_holds_up_the_next() {
    for message in [initialize("held"), notification("notifications/test")] {
        let (_directory, service, mut client) = started().await;
        let method = message["method"].as_str().unwrap().to_owned();
        service.hold(&method);
        client.send(message).await;
        service.journal.wait_for(&format!("{method} as -")).await;
        client.send(tool_call(1, "open")).await;
        assert_eq!(tool_text(&client.receive().await, 1), "called open");
        service.release_one();
        let ending = client.finish().await;
        assert_eq!(ending.exit_code, Some(0));
        let is_request = method == "initialize";
        assert_eq!(ending.messages.len(), usize::from(is_request));
    }
}

#[tokio::test]
async fn fast_call_is_answered_while_a_slow_one_runs() {
    for style in [Style::Streams, Style::PlainJson] {
        let (_directory, service, mut client) = started_with(style).await;
        client.send(tool_call("slow", "wait")).await;
        service.journal.wait_for("waiting").await;
        client.send(tool_call("fast", "open")).await;
        assert_eq!(tool_text(&client.receive().await, "fast"), "called open");
        service.release_one();
        assert_eq!(tool_text(&client.receive().await, "slow"), "released");
    }
}

#[tokio::test]
async fn progress_comes_before_the_result() {
    let (_directory, _service, mut client) = started().await;
    let params = json!({"name": "progress", "_meta": {"progressToken": "p"}});
    client.send(request(1, "tools/call", params)).await;
    receive_progress(&mut client, 1).await;
}

#[tokio::test]
async fn cancellation_closes_the_stream() {
    for style in [Style::Streams, Style::PlainJson] {
        let (_directory, service, mut client) = started_with(style).await;
        client.send(tool_call(1, "wait")).await;
        service.journal.wait_for("waiting").await;
        client.send(cancellation(1)).await;
        service.journal.wait_for("cancelled").await;
        client.send(tool_call(2, "open")).await;
        assert_eq!(tool_text(&client.receive().await, 2), "called open");
        let ending = client.finish().await;
        assert!(ending.messages.is_empty(), "{:?}", ending.messages);
        assert_eq!(service.journal.count("POST 202"), 0);
    }
}

#[tokio::test]
async fn end_of_input_ends_a_subscription() {
    let (_directory, service, mut client) = started().await;
    let params = json!({"notifications": {"toolsListChanged": true}});
    client
        .send(request(1, "subscriptions/listen", params))
        .await;
    let first = client.receive().await;
    assert_eq!(
        first["method"], "notifications/subscriptions/acknowledged",
        "{first}"
    );
    service.journal.wait_for("subscribed").await;
    assert_eq!(client.finish().await.exit_code, Some(0));
    service.journal.wait_for("unsubscribed").await;
}

#[tokio::test]
async fn end_of_input_lets_running_requests_finish() {
    let (_directory, service, mut client) = started().await;
    client.send(tool_call(1, "wait")).await;
    // The last line has no line break.
    client.send_text(&tool_call(2, "wait").to_string()).await;
    client.close_input();
    service.journal.wait_for_count("waiting", 2).await;
    service.release_one();
    service.release_one();
    let ending = client.finish().await;
    assert_eq!(ending.exit_code, Some(0));
    let mut ids: Vec<_> = ending
        .messages
        .iter()
        .map(|message| &message["id"])
        .collect();
    ids.sort_by_key(|id| id.as_i64());
    assert_eq!(ids, [1, 2]);
    for message in &ending.messages {
        assert_eq!(tool_text(message, message["id"].clone()), "released");
    }
}

#[tokio::test]
async fn input_that_ends_inside_a_message_is_a_parse_error() {
    let (_directory, _service, mut client) = started().await;
    client.send_text("nonsense\n").await;
    assert_eq!(client.receive().await["error"]["code"], -32700);
    client.send(tool_call(1, "open")).await;
    assert_eq!(tool_text(&client.receive().await, 1), "called open");
    let message = tool_call(2, "open").to_string();
    client.send_text(&message[..message.len() / 2]).await;
    let ending = client.finish().await;
    assert_eq!(ending.exit_code, Some(0));
    assert_eq!(ending.messages.len(), 1);
    assert_eq!(ending.messages[0]["error"]["code"], -32700);
    assert!(ending.messages[0].get("id").is_none());
}

#[tokio::test]
async fn large_results_arrive_whole_and_do_not_mix() {
    let (_directory, _service, mut client) = started().await;
    for id in 0..3 {
        client.send(tool_call(id, "large")).await;
    }
    let mut ids = Vec::new();
    for _ in 0..3 {
        let message = client.receive().await;
        let id = message["id"].as_i64().unwrap();
        let text = tool_text(&message, id);
        assert_eq!(text.len(), LARGE_RESULT_BYTES);
        assert!(text.bytes().all(|byte| byte == b'x'));
        ids.push(id);
    }
    ids.sort_unstable();
    assert_eq!(ids, [0, 1, 2]);
}

#[tokio::test]
async fn errors_of_the_service_are_passed_on() {
    let (_directory, _service, mut client) = started().await;
    client.send(request(1, "no/such/method", json!({}))).await;
    let answer = client.receive().await;
    assert_eq!(answer["id"], 1);
    assert_eq!(answer["error"]["code"], -32601);
    assert_eq!(answer["error"]["data"]["source"], Value::Null);
}

#[tokio::test]
async fn names_that_need_encoding_are_accepted() {
    let (_directory, _service, mut client) = started().await;
    client.send(tool_call(1, "öffnen")).await;
    assert_eq!(tool_text(&client.receive().await, 1), "called öffnen");
}

#[tokio::test]
async fn service_refuses_a_wrong_token() {
    let (directory, service, client) = started().await;
    assert_eq!(client.finish().await.exit_code, Some(0));
    let token_file = directory.path().join("token");
    fs::write(&token_file, "wrong-token\n").unwrap();
    fs::set_permissions(&token_file, fs::Permissions::from_mode(0o600)).unwrap();
    let token_file = token_file.to_str().unwrap();
    let arguments = ["--url", &service.url, "--token-file", token_file];
    let mut client = Client::start_with(directory.path(), arguments);
    client.send(tool_call(1, "open")).await;
    let answer = client.receive().await;
    assert!(error_text(&answer, 1).contains("did not accept the access token"));
    assert_eq!(service.journal.count("refused"), 1);

    // The right one is used as soon as it is there.
    fs::write(token_file, "secret\n").unwrap();
    client.send(tool_call(2, "open")).await;
    assert_eq!(tool_text(&client.receive().await, 2), "called open");
    let ending = client.finish().await;
    assert_eq!(ending.exit_code, Some(0));
    assert!(!ending.errors.contains("wrong-token"));
    assert!(!answer.to_string().contains("wrong-token"));
}

#[tokio::test]
async fn service_is_found_when_it_starts_and_when_it_moves() {
    let directory = TempDir::new().unwrap();
    let mut client = Client::start(directory.path());
    client.send(tool_call(1, "open")).await;
    assert_eq!(error_text(&client.receive().await, 1), NOT_RUNNING);

    let first = Service::start("one").await;
    first.publish(directory.path());
    client.send(tool_call(2, "open")).await;
    assert_eq!(tool_text(&client.receive().await, 2), "called open");

    let first_url = first.url.clone();
    first.stop(directory.path());
    client.send(tool_call(3, "open")).await;
    assert_eq!(error_text(&client.receive().await, 3), NOT_RUNNING);

    let second = Service::start("two").await;
    assert_ne!(second.url, first_url);
    second.publish(directory.path());
    client.send(tool_call(4, "open")).await;
    assert_eq!(tool_text(&client.receive().await, 4), "called open");
    assert_eq!(client.finish().await.exit_code, Some(0));
}

#[tokio::test]
async fn request_is_answered_when_the_service_dies() {
    let (directory, service, mut client) = started().await;
    client.send(tool_call(1, "wait")).await;
    service.journal.wait_for("waiting").await;
    service.stop(directory.path());
    let answer = client.receive().await;
    let error = error_text(&answer, 1);
    assert!(
        error.contains("may have carried out the request"),
        "{error}"
    );
    client.send(tool_call(2, "open")).await;
    assert_eq!(error_text(&client.receive().await, 2), NOT_RUNNING);
}

#[tokio::test]
async fn shared_file_is_refused() {
    let (directory, service, mut client) = started().await;
    let file = published_file(directory.path());
    fs::set_permissions(&file, fs::Permissions::from_mode(0o644)).unwrap();
    client.send(tool_call(1, "open")).await;
    let answer = client.receive().await;
    assert!(error_text(&answer, 1).contains("other users have access"));
    assert!(!answer.to_string().contains("secret"));
    assert_eq!(service.journal.count("POST 200"), 0);
    fs::set_permissions(&file, fs::Permissions::from_mode(0o600)).unwrap();
    client.send(tool_call(2, "open")).await;
    assert_eq!(tool_text(&client.receive().await, 2), "called open");
}

#[tokio::test]
async fn program_ends_when_nobody_reads_its_output() {
    let (_directory, service, mut client) = started().await;
    client.send(tool_call(1, "wait")).await;
    service.journal.wait_for("waiting").await;
    // Nothing is written after this, so no failed write can tell the program.
    let (_input, mut process, _errors) = client.close_output();
    let status = timeout(PATIENCE, process.wait()).await.unwrap().unwrap();
    assert_eq!(status.code(), Some(1));
    service.journal.wait_for("cancelled").await;
}

#[tokio::test]
async fn wrong_arguments_are_explained() {
    let directory = TempDir::new().unwrap();
    let ending = Client::start_with(directory.path(), ["--url"])
        .finish()
        .await;
    assert_eq!(ending.exit_code, Some(2));
    assert!(ending.errors.contains("--url needs a value"));
}
