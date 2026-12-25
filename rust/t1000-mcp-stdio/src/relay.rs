// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Carries every message of the client to the service and the answers back.

use std::{
    collections::HashMap,
    io,
    sync::{Arc, Mutex as SyncMutex, PoisonError},
    time::Duration,
};

use reqwest::{Response, StatusCode, header::CONTENT_TYPE};
use serde_json::Value;
use tokio::{
    io::{AsyncRead, AsyncWrite},
    sync::{Mutex, mpsc},
    task::{self, AbortHandle, JoinHandle, JoinSet},
    time::{sleep, timeout},
};

use crate::{
    connection::{Connection, connection_lost, refusal},
    event_stream::{EventReader, Position},
    failure::Failure,
    headers::sessionless_headers,
    lines::{read_lines, write_lines},
    message::{Call, Message, ServiceMessage, read_client_message},
    session::Session,
};

/// Lines waiting for a slow client before the service is made to wait too.
const WAITING_LINES: usize = 8;
/// The service only has to accept these messages, not to work on them.
const ACCEPT_TIMEOUT: Duration = Duration::from_secs(30);
const END_SESSION_TIMEOUT: Duration = Duration::from_secs(5);
const FIRST_RETRY: Duration = Duration::from_secs(1);
const LAST_RETRY: Duration = Duration::from_secs(30);

const INITIALIZED: &str = r#"{"jsonrpc":"2.0","method":"notifications/initialized"}"#;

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
    tokio::spawn(read_lines(input, input_lines));

    let relay = Arc::new(Relay {
        connection,
        output: output_lines,
        session: Mutex::default(),
        listener: SyncMutex::default(),
    });
    let finished = tokio::select! {
        () = relay.relay_lines(lines) => true,
        () = client_left => false,
        () = relay.output.closed() => false,
    };
    relay.end_session().await;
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
    connection: Connection,
    output: mpsc::Sender<String>,
    session: Mutex<Option<Arc<Session>>>,
    /// Receives what the service sends in a session without being asked.
    listener: SyncMutex<Option<JoinHandle<()>>>,
}

impl Relay {
    /// Relays all lines and waits for the answers. Dropping this future stops
    /// the requests that still run.
    async fn relay_lines(self: &Arc<Self>, mut lines: mpsc::Receiver<Vec<u8>>) {
        let mut running = RunningRequests::default();
        let mut input_open = true;
        while input_open || !running.is_empty() {
            tokio::select! {
                line = lines.recv(), if input_open => match line {
                    Some(line) => self.relay_line(line, &mut running).await,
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

    async fn relay_line(self: &Arc<Self>, line: Vec<u8>, running: &mut RunningRequests) {
        let message = match read_client_message(&line) {
            Ok(message) => message,
            Err((failure, id)) => return self.write(failure.to_line(id.as_ref())).await,
        };
        let line = String::from_utf8_lossy(&line).into_owned();
        // Everything but requests is delivered before the next line is read,
        // because the service has to get these messages in order.
        match message {
            Message::Request { id, call } if call.method == "initialize" => {
                self.initialize(id, line).await;
            }
            Message::Request { id, call } => {
                let relay = Arc::clone(self);
                running.start(id.clone(), call.clone(), async move {
                    let answer = match relay.answer(&id, &call, line).await {
                        Ok(answer) => answer.line,
                        Err(failure) => failure.to_line(Some(&id)),
                    };
                    relay.write(answer).await;
                });
            }
            Message::Notification {
                cancels: Some(id), ..
            } => {
                if running.is_in_session(&id) {
                    self.report(self.deliver_in_session(line).await);
                }
                running.cancel(&id);
            }
            Message::Notification { call, .. } => self.report(self.notify(&call, line).await),
            Message::Response => self.report(self.deliver_in_session(line).await),
        }
    }

    /// Hands a line to the writer. If the client is gone, `run` notices.
    async fn write(&self, line: String) {
        let _ = self.output.send(line).await;
    }

    /// Nobody waits for an answer to these messages, so people get the error.
    fn report(&self, delivered: Result<(), Failure>) {
        if let Err(failure) = delivered {
            eprintln!("t1000-mcp-stdio: {}", failure.message);
        }
    }

    async fn answer(
        self: &Arc<Self>,
        id: &Value,
        call: &Call,
        line: String,
    ) -> Result<ServiceMessage, Failure> {
        if call.version.is_some() {
            let headers = sessionless_headers(call)?;
            let response = self.connection.post(headers, line).await?;
            return self.read_answer(id, response, None).await;
        }
        let (response, session) = self.post_in_session(line).await?;
        self.read_answer(id, response, session.as_deref()).await
    }

    async fn notify(self: &Arc<Self>, call: &Call, line: String) -> Result<(), Failure> {
        let session = self.session.lock().await.clone();
        if let Some(session) = session.filter(|_| call.version.is_none()) {
            self.deliver_in_session(line).await?;
            if call.method == "notifications/initialized" {
                self.start_listener(session);
            }
            return Ok(());
        }
        let headers = sessionless_headers(call)?;
        let response = accepted_in_time(self.connection.post(headers, line)).await?;
        check_accepted(response).await
    }

    async fn deliver_in_session(self: &Arc<Self>, line: String) -> Result<(), Failure> {
        let (response, _) = accepted_in_time(self.post_in_session(line)).await?;
        check_accepted(response).await
    }

    /// Reads up to the answer and passes on the messages before it. In a
    /// session a stream that ends early is continued.
    async fn read_answer(
        &self,
        id: &Value,
        mut response: Response,
        session: Option<&Session>,
    ) -> Result<ServiceMessage, Failure> {
        if !is_event_stream(&response) {
            return read_plain_answer(id, response).await;
        }
        let mut position = Position::default();
        loop {
            let mut reader = EventReader::continuing(position);
            if let Some(answer) = self.relay_events(response, &mut reader, Some(id)).await {
                return Ok(answer);
            }
            position = reader.position;
            let (Some(session), Some(last_event_id), true) =
                (session, &position.last_event_id, reader.events > 0)
            else {
                return Err(connection_lost());
            };
            sleep(position.retry.unwrap_or(FIRST_RETRY)).await;
            response = self
                .connection
                .listen(session.headers(), Some(last_event_id))
                .await
                .ok()
                .filter(is_event_stream)
                .ok_or_else(connection_lost)?;
        }
    }

    /// Writes each message of a stream as it arrives. Stops at its end or at
    /// the answer to `id`, which it returns.
    async fn relay_events(
        &self,
        mut response: Response,
        reader: &mut EventReader,
        id: Option<&Value>,
    ) -> Option<ServiceMessage> {
        while let Ok(Some(bytes)) = response.chunk().await {
            for text in reader.read(&bytes) {
                let Some(message) = ServiceMessage::read(&text) else {
                    eprintln!("t1000-mcp-stdio: T1000 sent an event that is not a message");
                    continue;
                };
                if id.is_some_and(|id| message.answers(id)) {
                    return Some(message);
                }
                self.write(message.line).await;
            }
        }
        None
    }

    async fn initialize(&self, id: Value, line: String) {
        let answer = match self.open_session(id.clone(), line).await {
            Ok((answer, session)) => {
                if let Some(session) = session {
                    self.end_session().await;
                    *self.session.lock().await = Some(Arc::new(session));
                }
                answer.line
            }
            Err(failure) => failure.to_line(Some(&id)),
        };
        self.write(answer).await;
    }

    async fn open_session(
        &self,
        id: Value,
        line: String,
    ) -> Result<(ServiceMessage, Option<Session>), Failure> {
        let response = self
            .connection
            .post(Default::default(), line.clone())
            .await?;
        let session_id = Session::id_in(&response);
        let answer = self.read_answer(&id, response, None).await?;
        let session = Session::opened(line, id, session_id, &answer);
        Ok((answer, session))
    }

    /// Sends a message in the current session. If the service no longer knows
    /// the session, it did not act on the message, which then goes to a new one.
    async fn post_in_session(
        self: &Arc<Self>,
        line: String,
    ) -> Result<(Response, Option<Arc<Session>>), Failure> {
        let session = self.session.lock().await.clone();
        let headers = session.as_ref().map(|session| session.headers());
        let response = self
            .connection
            .post(headers.unwrap_or_default(), line.clone())
            .await?;
        match session {
            Some(ended) if ended.has_id() && response.status() == StatusCode::NOT_FOUND => {
                let session = self.renew_session(&ended).await?;
                let response = self.connection.post(session.headers(), line).await?;
                Ok((response, Some(session)))
            }
            session => Ok((response, session)),
        }
    }

    /// Repeats the client's handshake, which the client itself does only once.
    /// Of several requests that find the session ended, the first does it.
    async fn renew_session(
        self: &Arc<Self>,
        ended: &Arc<Session>,
    ) -> Result<Arc<Session>, Failure> {
        let mut current = self.session.lock().await;
        if let Some(session) = current.as_ref().filter(|now| !Arc::ptr_eq(now, ended)) {
            return Ok(Arc::clone(session));
        }
        let session = accepted_in_time(async {
            let id = ended.initialize_id.clone();
            let (answer, session) = self.open_session(id, ended.initialize.clone()).await?;
            let session = session.ok_or_else(|| {
                Failure::not_delivered(format!("T1000 refused a new session: {}", answer.line))
            })?;
            let initialized = self.connection.post(session.headers(), INITIALIZED.into());
            check_accepted(initialized.await?).await?;
            Ok(Arc::new(session))
        })
        .await?;
        *current = Some(Arc::clone(&session));
        self.start_listener(Arc::clone(&session));
        Ok(session)
    }

    fn start_listener(self: &Arc<Self>, session: Arc<Session>) {
        let listener = tokio::spawn(listen(Arc::clone(self), session));
        self.replace_listener(Some(listener));
    }

    fn replace_listener(&self, listener: Option<JoinHandle<()>>) {
        let mut current = self.listener.lock().unwrap_or_else(PoisonError::into_inner);
        if let Some(previous) = std::mem::replace(&mut *current, listener) {
            previous.abort();
        }
    }

    /// Tells the service that the session, if there is one, is not needed any
    /// more. The service may refuse, or be gone; it forgets the session anyway.
    async fn end_session(&self) {
        self.replace_listener(None);
        let session = self.session.lock().await.take();
        if let Some(session) = session.filter(|session| session.has_id()) {
            let ended = self.connection.delete(session.headers());
            let _ = timeout(END_SESSION_TIMEOUT, ended).await;
        }
    }
}

/// Receives messages of a session that belong to no request, until the service
/// refuses: it offers no such stream or no longer knows the session.
async fn listen(relay: Arc<Relay>, session: Arc<Session>) {
    let mut position = Position::default();
    let mut delay = FIRST_RETRY;
    loop {
        let last_event_id = position.last_event_id.as_deref();
        let response = relay
            .connection
            .listen(session.headers(), last_event_id)
            .await;
        if let Ok(response) = response {
            if !is_event_stream(&response) {
                return;
            }
            let mut reader = EventReader::continuing(position);
            relay.relay_events(response, &mut reader, None).await;
            if reader.events > 0 {
                delay = FIRST_RETRY;
            }
            position = reader.position;
        }
        sleep(position.retry.unwrap_or_default().max(delay)).await;
        delay = (delay * 2).min(LAST_RETRY);
    }
}

async fn accepted_in_time<T>(
    exchange: impl Future<Output = Result<T, Failure>>,
) -> Result<T, Failure> {
    timeout(ACCEPT_TIMEOUT, exchange)
        .await
        .unwrap_or_else(|_| Err(Failure::no_answer("T1000 did not react in time")))
}

async fn check_accepted(response: Response) -> Result<(), Failure> {
    let status = response.status();
    if status.is_success() {
        return Ok(());
    }
    let body = response.text().await.unwrap_or_default();
    Err(refusal(status, &body))
}

async fn read_plain_answer(id: &Value, response: Response) -> Result<ServiceMessage, Failure> {
    let status = response.status();
    let body = response.bytes().await.map_err(|_| connection_lost())?;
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

fn is_event_stream(response: &Response) -> bool {
    let content_type = response.headers().get(CONTENT_TYPE);
    response.status().is_success()
        && content_type
            .and_then(|value| value.to_str().ok())
            .and_then(|value| value.split(';').next())
            .is_some_and(|value| value.trim().eq_ignore_ascii_case("text/event-stream"))
}

/// The requests that are not answered yet, each in a task of its own.
#[derive(Default)]
struct RunningRequests {
    tasks: JoinSet<()>,
    requests: HashMap<task::Id, RunningRequest>,
}

struct RunningRequest {
    id: Value,
    call: Call,
    task: AbortHandle,
}

impl RunningRequests {
    fn start(&mut self, id: Value, call: Call, work: impl Future<Output = ()> + Send + 'static) {
        let task = self.tasks.spawn(work);
        self.requests
            .insert(task.id(), RunningRequest { id, call, task });
    }

    fn is_empty(&self) -> bool {
        self.tasks.is_empty()
    }

    /// Waits for the next task to end. If it crashed, its request still needs
    /// an answer, and this returns the ID.
    async fn next_finished(&mut self) -> Option<Value> {
        let (task, crashed) = match self.tasks.join_next_with_id().await? {
            Ok((task, ())) => (task, false),
            Err(error) => (error.id(), error.is_panic()),
        };
        let request = self.requests.remove(&task)?;
        crashed.then_some(request.id)
    }

    /// Whether `id` is a request that the service has to be told to cancel.
    /// Outside a session, closing the stream says that.
    fn is_in_session(&self, id: &Value) -> bool {
        let mut requests = self.requests.values();
        requests.any(|request| request.id == *id && request.call.version.is_none())
    }

    /// Closes the stream of a request. The client expects nothing more from it,
    /// and the service may never answer it.
    fn cancel(&self, id: &Value) {
        self.stop(|request| request.id == *id);
    }

    /// Subscriptions are only answered when they end, so nothing waits for them.
    fn stop_subscriptions(&self) {
        self.stop(|request| request.call.method == "subscriptions/listen");
    }

    fn stop(&self, applies: impl Fn(&RunningRequest) -> bool) {
        for request in self.requests.values().filter(|request| applies(request)) {
            request.task.abort();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn call(method: &str, version: Option<&str>) -> Call {
        Call {
            method: method.into(),
            version: version.map(Into::into),
            name: None,
        }
    }

    #[tokio::test]
    async fn cancelled_request_ends_without_an_answer() {
        let mut running = RunningRequests::default();
        let forever = std::future::pending::<()>;
        running.start(json!(1), call("tools/call", Some("2026-07-28")), forever());
        running.start(json!(2), call("tools/call", None), forever());
        assert!(!running.is_in_session(&json!(1)));
        assert!(running.is_in_session(&json!(2)));
        assert!(!running.is_in_session(&json!("2")));
        for id in [1, 2] {
            running.cancel(&json!(id));
            assert_eq!(running.next_finished().await, None);
        }
        assert!(running.is_empty());
    }

    #[tokio::test]
    async fn end_of_input_stops_only_subscriptions() {
        let mut running = RunningRequests::default();
        let version = Some("2026-07-28");
        let forever = std::future::pending::<()>();
        running.start(json!(1), call("subscriptions/listen", version), forever);
        running.start(json!(2), call("tools/call", version), async {});
        running.stop_subscriptions();
        running.next_finished().await;
        running.next_finished().await;
        assert!(running.is_empty());
    }

    #[tokio::test]
    async fn crashed_request_is_reported_with_its_id() {
        let mut running = RunningRequests::default();
        running.start(json!("a"), call("tools/call", None), async {
            panic!("expected in this test")
        });
        assert_eq!(running.next_finished().await, Some(json!("a")));
        assert!(running.is_empty());
    }
}
