// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Carries every message of the client to the service and the answers back.

use std::{
    collections::HashMap,
    io,
    sync::{Arc, Mutex, MutexGuard, PoisonError},
    time::Duration,
};

use reqwest::{
    Response, StatusCode,
    header::{CONTENT_TYPE, HeaderMap},
};
use serde_json::Value;
use tokio::{
    io::{AsyncRead, AsyncWrite},
    sync::mpsc,
    task::{self, AbortHandle, JoinSet},
    time::timeout,
};

use crate::{
    connection::{Connection, connection_lost, refusal},
    event_stream::{EventReader, append_within},
    failure::{Failure, MESSAGE_LIMIT},
    headers::{Introduction, SESSION_ID, message_headers},
    lines::{read_lines, write_lines},
    message::{Call, Message, ServiceMessage, read_client_message},
};

/// Lines waiting for a slow client before the service is made to wait too.
const WAITING_LINES: usize = 8;
/// The service only has to accept a notification, not to work on it.
const ACCEPT_TIMEOUT: Duration = Duration::from_secs(30);

/// Relays until the input ends and every request is answered. Fails if the
/// client leaves before that, which `client_left` tells.
pub async fn run(
    connection: Connection,
    input: impl AsyncRead + Send + Unpin + 'static,
    output: impl AsyncWrite + Send + Unpin + 'static,
    client_left: impl Future<Output = ()>,
) -> io::Result<()> {
    let (output_lines, written_lines) = mpsc::channel(WAITING_LINES);
    let writer = tokio::spawn(write_lines(written_lines, output));
    let (input_lines, lines) = mpsc::channel(1);
    tokio::spawn(read_lines(input, MESSAGE_LIMIT, input_lines));

    let connection = Arc::new(connection);
    let staying = tokio::spawn({
        let connection = connection.clone();
        async move { connection.stay().await }
    });
    let relay = Arc::new(Relay {
        connection,
        output: output_lines,
        introduction: Mutex::default(),
    });
    let finished = tokio::select! {
        () = relay.relay_lines(lines) => true,
        () = client_left => false,
        () = relay.output.closed() => false,
    };
    staying.abort();
    drop(relay);
    writer.await??;
    if finished {
        Ok(())
    } else {
        Err(io::Error::new(
            io::ErrorKind::BrokenPipe,
            "the client closed the output",
        ))
    }
}

struct Relay {
    connection: Arc<Connection>,
    output: mpsc::Sender<String>,
    introduction: Mutex<Introduction>,
}

impl Relay {
    /// Relays all lines and waits for the answers. Dropping this future stops
    /// the messages that are still on their way.
    async fn relay_lines(self: &Arc<Self>, mut lines: mpsc::Receiver<Result<Vec<u8>, Failure>>) {
        let mut running = RunningMessages::default();
        let mut input_open = true;
        while input_open || !running.is_empty() {
            tokio::select! {
                line = lines.recv(), if input_open => match line {
                    Some(Ok(line)) => self.relay_line(line, &mut running).await,
                    Some(Err(failure)) => self.write(failure.to_line(None)).await,
                    None => {
                        input_open = false;
                        running.stop_subscriptions();
                    }
                },
                crashed = running.next_finished(), if !running.is_empty() => {
                    if let Some(id) = crashed {
                        let failure = Failure::no_answer("t1000-mcp-stdio failed on this request");
                        self.write(failure.to_line(Some(&id))).await;
                    }
                }
            }
        }
    }

    /// Starts to relay one line. Each message has a task of its own, so none
    /// can hold up the next.
    async fn relay_line(self: &Arc<Self>, line: Vec<u8>, running: &mut RunningMessages) {
        let message = match read_client_message(&line) {
            Ok(message) => message,
            Err((failure, id)) => return self.write(failure.to_line(id.as_ref())).await,
        };
        let line = String::from_utf8_lossy(&line).into_owned();
        let relay = Arc::clone(self);
        match message {
            Message::Request { id, call } => {
                running.start(Some(id.clone()), call.clone(), async move {
                    let answer = match relay.answer(&id, &call, line).await {
                        Ok(answer) => answer.line,
                        Err(failure) => failure.to_line(Some(&id)),
                    };
                    relay.write(answer).await;
                });
            }
            Message::Notification {
                cancels: Some(id), ..
            } => running.cancel(&id),
            Message::Notification { call, .. } => {
                running.start(None, call.clone(), async move {
                    if let Err(failure) = relay.notify(&call, line).await {
                        eprintln!("t1000-mcp-stdio: {}", failure.message);
                    }
                });
            }
            Message::Response => {
                eprintln!("t1000-mcp-stdio: ignored an answer, because T1000 asked nothing");
            }
        }
    }

    /// Hands a line to the writer. If the client is gone, `run` notices.
    async fn write(&self, line: String) {
        let _ = self.output.send(line).await;
    }

    async fn answer(
        &self,
        id: &Value,
        call: &Call,
        line: String,
    ) -> Result<ServiceMessage, Failure> {
        if call.method != "initialize" {
            let response = self.connection.post(self.headers(call)?, line).await?;
            return self.read_answer(id, response).await;
        }
        let headers = message_headers(call, &Introduction::default())?;
        let response = self.connection.post(headers, line).await?;
        if response.headers().contains_key(SESSION_ID) {
            return Err(Failure::no_answer(
                "This service works with MCP sessions, so it is not T1000. \
                 t1000-mcp-stdio works with T1000 only.",
            ));
        }
        let answer = self.read_answer(id, response).await?;
        if let Some(version) = answer.negotiated_version() {
            *self.introduction() = Introduction {
                version: Some(version.to_owned()),
                client: call.client.clone(),
            };
        }
        Ok(answer)
    }

    async fn notify(&self, call: &Call, line: String) -> Result<(), Failure> {
        let headers = self.headers(call)?;
        let exchange = async {
            let response = self.connection.post(headers, line).await?;
            let status = response.status();
            if status.is_success() {
                return Ok(());
            }
            let body = read_body(response).await?;
            Err(refusal(status, &String::from_utf8_lossy(&body)))
        };
        timeout(ACCEPT_TIMEOUT, exchange)
            .await
            .unwrap_or_else(|_| Err(Failure::no_answer("T1000 did not react in time")))
    }

    fn headers(&self, call: &Call) -> Result<HeaderMap, Failure> {
        message_headers(call, &self.introduction())
    }

    fn introduction(&self) -> MutexGuard<'_, Introduction> {
        let introduction = self.introduction.lock();
        introduction.unwrap_or_else(PoisonError::into_inner)
    }

    /// Reads up to the answer and passes on the messages before it.
    async fn read_answer(
        &self,
        id: &Value,
        mut response: Response,
    ) -> Result<ServiceMessage, Failure> {
        if !is_event_stream(&response) {
            return read_plain_answer(id, response).await;
        }
        let mut reader = EventReader::new(MESSAGE_LIMIT);
        while let Ok(Some(bytes)) = response.chunk().await {
            for text in reader.read(&bytes)? {
                let Some(message) = ServiceMessage::read(&text) else {
                    eprintln!("t1000-mcp-stdio: T1000 sent an event that is not a message");
                    continue;
                };
                if message.answers(id) {
                    return Ok(message);
                }
                self.write(message.line).await;
            }
        }
        Err(connection_lost())
    }
}

async fn read_plain_answer(id: &Value, response: Response) -> Result<ServiceMessage, Failure> {
    let status = response.status();
    let body = read_body(response).await?;
    let message = ServiceMessage::read(&body);
    let answer = if status.is_success() {
        message.filter(|message| message.answers(id))
    } else if status == StatusCode::UNAUTHORIZED {
        None
    } else {
        message.and_then(|message| message.into_error_for(id))
    };
    answer.ok_or_else(|| refusal(status, &String::from_utf8_lossy(&body)))
}

async fn read_body(mut response: Response) -> Result<Vec<u8>, Failure> {
    let mut body = Vec::new();
    while let Some(bytes) = response.chunk().await.map_err(|_| connection_lost())? {
        append_within(MESSAGE_LIMIT, &mut body, &bytes)?;
    }
    Ok(body)
}

fn is_event_stream(response: &Response) -> bool {
    let content_type = response.headers().get(CONTENT_TYPE);
    response.status().is_success()
        && content_type
            .and_then(|value| value.to_str().ok())
            .and_then(|value| value.split(';').next())
            .is_some_and(|value| value.trim().eq_ignore_ascii_case("text/event-stream"))
}

/// The messages that are not dealt with yet, each in a task of its own.
#[derive(Default)]
struct RunningMessages {
    tasks: JoinSet<()>,
    messages: HashMap<task::Id, RunningMessage>,
}

struct RunningMessage {
    /// Notifications have none.
    id: Option<Value>,
    call: Call,
    task: AbortHandle,
}

impl RunningMessages {
    fn start(
        &mut self,
        id: Option<Value>,
        call: Call,
        work: impl Future<Output = ()> + Send + 'static,
    ) {
        let task = self.tasks.spawn(work);
        self.messages
            .insert(task.id(), RunningMessage { id, call, task });
    }

    fn is_empty(&self) -> bool {
        self.tasks.is_empty()
    }

    /// Waits for the next task to end. If it crashed on a request, that still
    /// needs an answer, and this returns the ID.
    async fn next_finished(&mut self) -> Option<Value> {
        let (task, crashed) = match self.tasks.join_next_with_id().await? {
            Ok((task, ())) => (task, false),
            Err(error) => (error.id(), error.is_panic()),
        };
        let message = self.messages.remove(&task)?;
        message.id.filter(|_| crashed)
    }

    /// Closes the stream of a request, which cancels it in the service.
    fn cancel(&self, id: &Value) {
        self.stop(|message| message.id.as_ref() == Some(id));
    }

    /// Subscriptions are only answered when they end, so nothing waits for them.
    fn stop_subscriptions(&self) {
        self.stop(|message| message.call.method == "subscriptions/listen");
    }

    fn stop(&self, applies: impl Fn(&RunningMessage) -> bool) {
        for message in self.messages.values().filter(|message| applies(message)) {
            message.task.abort();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::future::pending;

    fn call(method: &str) -> Call {
        Call {
            method: method.into(),
            ..Call::default()
        }
    }

    #[tokio::test]
    async fn cancelled_request_ends_without_an_answer() {
        let mut running = RunningMessages::default();
        running.start(Some(json!(1)), call("tools/call"), pending());
        running.start(Some(json!("1")), call("tools/call"), async {});
        running.cancel(&json!(1));
        assert_eq!(running.next_finished().await, None);
        assert_eq!(running.next_finished().await, None);
        assert!(running.is_empty());
    }

    #[tokio::test]
    async fn end_of_input_stops_only_subscriptions() {
        let mut running = RunningMessages::default();
        running.start(Some(json!(1)), call("subscriptions/listen"), pending());
        running.start(Some(json!(2)), call("tools/call"), async {});
        running.stop_subscriptions();
        running.next_finished().await;
        running.next_finished().await;
        assert!(running.is_empty());
    }

    #[tokio::test]
    async fn crash_is_reported_with_the_id_of_the_request() {
        for id in [Some(json!("a")), None] {
            let mut running = RunningMessages::default();
            running.start(id.clone(), call("tools/call"), async {
                panic!("expected in this test")
            });
            assert_eq!(running.next_finished().await, id);
            assert!(running.is_empty());
        }
    }
}
