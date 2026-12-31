// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! A small MCP service in the place of T1000, with the same checks.

use std::{
    fs, io,
    os::unix::fs::PermissionsExt,
    path::Path,
    pin::Pin,
    sync::{Arc, Mutex},
    task::{Context, Poll},
    thread::{self, JoinHandle},
    time::Duration,
};

use axum::{
    body::Body, extract::Request, http::StatusCode, middleware::Next, response::IntoResponse,
};
use rmcp::{
    ErrorData, RoleServer, ServerHandler,
    model::{
        CallToolRequestParams, CallToolResponse, CallToolResult, ContentBlock,
        ProgressNotificationParam, ServerCapabilities, ServerConfig, SubscriptionFilter,
    },
    service::{RequestContext, SubscriptionContext},
    transport::streamable_http_server::{
        StreamableHttpServerConfig, StreamableHttpService, session::local::LocalSessionManager,
    },
};
use serde_json::json;
use tokio::{
    io::{AsyncRead, ReadBuf},
    net::TcpListener,
    runtime::Builder,
    sync::{Notify, Semaphore, oneshot},
    time::timeout,
};
use tokio_util::io::ReaderStream;

pub const LARGE_RESULT_BYTES: usize = 5 * 1024 * 1024;

/// What happened in the service, in order. Tests wait for entries.
#[derive(Clone, Default)]
pub struct Journal {
    entries: Arc<Mutex<Vec<String>>>,
    changed: Arc<Notify>,
}

impl Journal {
    fn add(&self, entry: impl Into<String>) {
        self.entries.lock().unwrap().push(entry.into());
        self.changed.notify_waiters();
    }

    pub fn count(&self, entry: &str) -> usize {
        let entries = self.entries.lock().unwrap();
        entries.iter().filter(|other| *other == entry).count()
    }

    pub async fn wait_for(&self, entry: &str) {
        self.wait_for_count(entry, 1).await;
    }

    pub async fn wait_for_count(&self, entry: &str, count: usize) {
        let arrival = async {
            loop {
                let changed = self.changed.notified();
                tokio::pin!(changed);
                changed.as_mut().enable();
                if self.count(entry) >= count {
                    return;
                }
                changed.await;
            }
        };
        if timeout(super::PATIENCE, arrival).await.is_err() {
            let entries = self.entries.lock().unwrap();
            panic!("no {count} x {entry:?} in {entries:?}");
        }
    }
}

#[derive(Clone)]
struct Tools {
    journal: Journal,
    releases: Arc<Semaphore>,
}

impl ServerHandler for Tools {
    fn get_info(&self) -> ServerConfig {
        let capabilities = ServerCapabilities::builder()
            .enable_tools()
            .enable_tool_list_changed()
            .build();
        ServerConfig::new(capabilities)
    }

    fn accepted_subscription_filter(
        &self,
        requested: &SubscriptionFilter,
    ) -> Option<SubscriptionFilter> {
        Some(requested.clone())
    }

    async fn listen(&self, context: SubscriptionContext) -> Result<(), ErrorData> {
        self.journal.add("subscribed");
        context.cancelled().await;
        self.journal.add("unsubscribed");
        Ok(())
    }

    async fn call_tool(
        &self,
        request: CallToolRequestParams,
        context: RequestContext<RoleServer>,
    ) -> Result<CallToolResponse, ErrorData> {
        let internal =
            |error: rmcp::ServiceError| ErrorData::internal_error(error.to_string(), None);
        let text = match request.name.as_ref() {
            "wait" => {
                self.journal.add("waiting");
                tokio::select! {
                    release = self.releases.acquire() => {
                        release.unwrap().forget();
                        "released".to_owned()
                    }
                    () = context.ct.cancelled() => {
                        self.journal.add("cancelled");
                        "cancelled".to_owned()
                    }
                }
            }
            "progress" => {
                let token = context.meta.get_progress_token();
                let token = token.ok_or_else(|| ErrorData::invalid_params("no token", None))?;
                for step in 1..=3 {
                    let progress = ProgressNotificationParam::new(token.clone(), step.into());
                    let sent = context.peer.notify_progress(progress).await;
                    sent.map_err(internal)?;
                }
                "done".to_owned()
            }
            "large" => "x".repeat(LARGE_RESULT_BYTES),
            name => format!("called {name}"),
        };
        Ok(CallToolResult::success(vec![ContentBlock::text(text)]).into())
    }
}

/// What the service does before it handles a message.
#[derive(Clone)]
struct Guard {
    token: String,
    journal: Journal,
    held_method: Arc<Mutex<Option<String>>>,
    releases: Arc<Semaphore>,
}

impl Guard {
    /// Refuses everybody without the token and notes who asks for what.
    async fn check(self, request: Request, next: Next) -> impl IntoResponse {
        if request.uri().path() == "/mcp/presence" {
            return self.stay(&request).into_response();
        }
        if header(&request, "authorization") != format!("Bearer {}", self.token) {
            self.journal.add("refused");
            return StatusCode::UNAUTHORIZED.into_response();
        }
        let method = header(&request, "mcp-method");
        let version = header(&request, "mcp-protocol-version");
        self.journal.add(format!("{method} as {version}"));
        if self.held_method.lock().unwrap().as_ref() == Some(&method) {
            self.releases.acquire().await.unwrap().forget();
        }
        let http_method = request.method().to_string();
        let response = next.run(request).await;
        let status = response.status().as_u16();
        self.journal.add(format!("{http_method} {status}"));
        response
    }
}

impl Guard {
    /// An answer that goes on for as long as the client is there.
    fn stay(&self, request: &Request) -> impl IntoResponse + use<> {
        if header(request, "authorization") != format!("Bearer {}", self.token) {
            return StatusCode::UNAUTHORIZED.into_response();
        }
        assert_eq!(header(request, "t1000-client-id").len(), 32);
        self.journal.add("client is there");
        Body::from_stream(ReaderStream::new(Staying(self.journal.clone()))).into_response()
    }
}

/// Never has anything to read. Notes when nobody reads it any more.
struct Staying(Journal);

impl AsyncRead for Staying {
    fn poll_read(
        self: Pin<&mut Self>,
        _: &mut Context<'_>,
        _: &mut ReadBuf<'_>,
    ) -> Poll<io::Result<()>> {
        Poll::Pending
    }
}

impl Drop for Staying {
    fn drop(&mut self) {
        self.0.add("client is gone");
    }
}

fn header(request: &Request, name: &str) -> String {
    let value = request.headers().get(name);
    let value = value.and_then(|value| value.to_str().ok());
    value.unwrap_or("-").to_owned()
}

/// How the service answers.
#[derive(Clone, Copy, PartialEq)]
pub enum Style {
    /// Like T1000, with a stream for each request.
    Streams,
    /// Simple answers are plain JSON.
    PlainJson,
    /// With the sessions of older protocol versions, unlike T1000.
    Sessions,
}

/// A running service. Its runtime has one thread of its own. When that ends, no
/// part of the service runs any more to say goodbye, as if it had been killed.
pub struct Service {
    pub journal: Journal,
    pub url: String,
    pub token: String,
    held_method: Arc<Mutex<Option<String>>>,
    releases: Arc<Semaphore>,
    running: Option<(oneshot::Sender<()>, JoinHandle<()>)>,
}

impl Service {
    pub async fn start(token: &str) -> Self {
        Self::start_with(token, Style::Streams).await
    }

    pub async fn start_with(token: &str, style: Style) -> Self {
        let journal = Journal::default();
        let releases = Arc::new(Semaphore::new(0));
        let held_method = Arc::<Mutex<Option<String>>>::default();
        let tools = Tools {
            journal: journal.clone(),
            releases: releases.clone(),
        };
        let guard = Guard {
            token: token.to_owned(),
            journal: journal.clone(),
            held_method: held_method.clone(),
            releases: releases.clone(),
        };
        let config = StreamableHttpServerConfig::default()
            .with_legacy_session_mode(style == Style::Sessions)
            .with_json_response(style == Style::PlainJson)
            .with_sse_keep_alive(Some(Duration::from_millis(50)))
            .enforce_origin_validation();
        let sessions = Arc::new(LocalSessionManager::default());
        let mcp = StreamableHttpService::new(move || Ok(tools.clone()), sessions, config);
        let check = move |request: Request, next: Next| guard.clone().check(request, next);
        let router = axum::Router::new()
            .route_service("/mcp", mcp)
            .layer(axum::middleware::from_fn(check));

        let (url_sender, url) = oneshot::channel();
        let (stop, stopped) = oneshot::channel::<()>();
        let thread = thread::spawn(move || {
            let runtime = Builder::new_current_thread().enable_all().build();
            runtime.unwrap().block_on(async move {
                let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
                let url = format!("http://{}/mcp", listener.local_addr().unwrap());
                url_sender.send(url).unwrap();
                tokio::spawn(async move { axum::serve(listener, router).await });
                let _ = stopped.await;
            });
        });
        Self {
            journal,
            url: url.await.unwrap(),
            token: token.to_owned(),
            held_method,
            releases,
            running: Some((stop, thread)),
        }
    }

    /// From now on, messages with this method wait for a release.
    pub fn hold(&self, method: &str) {
        *self.held_method.lock().unwrap() = Some(method.to_owned());
    }

    /// Lets one waiting call or held message go on.
    pub fn release_one(&self) {
        self.releases.add_permits(1);
    }

    /// Writes the file by which programs of the same user find the service.
    pub fn publish(&self, runtime_directory: &Path) {
        let content = json!({"url": self.url, "token": self.token}).to_string();
        let file = published_file(runtime_directory);
        fs::create_dir_all(file.parent().unwrap()).unwrap();
        fs::write(&file, content).unwrap();
        fs::set_permissions(&file, fs::Permissions::from_mode(0o600)).unwrap();
    }

    /// Ends the service with all its connections.
    pub fn stop(mut self, runtime_directory: &Path) {
        fs::remove_file(published_file(runtime_directory)).unwrap();
        self.shut_down();
    }

    fn shut_down(&mut self) {
        if let Some((stop, thread)) = self.running.take() {
            drop(stop);
            thread.join().unwrap();
        }
    }
}

impl Drop for Service {
    fn drop(&mut self) {
        self.shut_down();
    }
}

pub fn published_file(runtime_directory: &Path) -> std::path::PathBuf {
    runtime_directory.join("t1000/mcp.json")
}
