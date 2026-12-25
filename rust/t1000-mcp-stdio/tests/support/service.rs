// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! A small MCP service in the place of T1000, with the same checks.

use std::{
    fs,
    os::unix::fs::PermissionsExt,
    path::Path,
    sync::{Arc, Mutex},
    thread::{self, JoinHandle},
    time::Duration,
};

use axum::{extract::Request, middleware::Next, response::IntoResponse};
use rmcp::{
    ErrorData, RoleServer, ServerHandler,
    model::{
        CallToolRequestParams, CallToolResponse, CallToolResult, ContentBlock,
        ProgressNotificationParam, ServerCapabilities, ServerConfig, ServerRequest,
        SubscriptionFilter,
    },
    service::{NotificationContext, RequestContext, SubscriptionContext},
    transport::streamable_http_server::{
        StreamableHttpServerConfig, StreamableHttpService, session::local::LocalSessionManager,
    },
};
use serde_json::json;
use tokio::{
    net::TcpListener,
    runtime::Builder,
    sync::{Notify, Semaphore, oneshot},
    time::timeout,
};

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
    sessions: Arc<LocalSessionManager>,
}

impl ServerHandler for Tools {
    fn get_info(&self) -> ServerConfig {
        let capabilities = ServerCapabilities::builder()
            .enable_tools()
            .enable_tool_list_changed()
            .build();
        ServerConfig::new(capabilities)
    }

    async fn on_initialized(&self, _context: NotificationContext<RoleServer>) {
        self.journal.add("initialized");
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
            "announce" => {
                let sent = context.peer.notify_tool_list_changed().await;
                sent.map_err(internal)?;
                "announced".to_owned()
            }
            "ask" => {
                let ping = ServerRequest::PingRequest(Default::default());
                context.peer.send_request(ping).await.map_err(internal)?;
                "client answered".to_owned()
            }
            "hang up" => {
                self.close_streams().await;
                "sent after the stream was closed".to_owned()
            }
            "close listener" => {
                self.close_listeners().await;
                "closed".to_owned()
            }
            "large" => "x".repeat(LARGE_RESULT_BYTES),
            name => format!("called {name}"),
        };
        Ok(CallToolResult::success(vec![ContentBlock::text(text)]).into())
    }
}

impl Tools {
    /// Closes the connection of the first request in every session, as a
    /// service may do at any time. The client has to ask for the rest.
    async fn close_streams(&self) {
        for session in self.sessions.sessions.read().await.values() {
            let retry = Some(Duration::from_millis(10));
            session.close_sse_stream(0, retry).await.unwrap();
        }
    }

    /// The same for the streams that belong to no request.
    async fn close_listeners(&self) {
        for session in self.sessions.sessions.read().await.values() {
            let retry = Some(Duration::from_millis(10));
            session.close_standalone_sse_stream(retry).await.unwrap();
        }
    }
}

/// Refuses everybody without the token and notes who asks for what.
async fn guard(token: String, journal: Journal, request: Request, next: Next) -> impl IntoResponse {
    let authorization = request.headers().get("authorization");
    if authorization.is_none_or(|value| value != &format!("Bearer {token}")) {
        journal.add("refused");
        return axum::http::StatusCode::UNAUTHORIZED.into_response();
    }
    let method = request.method().to_string();
    let response = next.run(request).await;
    journal.add(format!("{method} {}", response.status().as_u16()));
    response
}

/// A running service. Its runtime has one thread of its own. When that ends, no
/// part of the service runs any more to say goodbye, as if it had been killed.
pub struct Service {
    pub journal: Journal,
    pub url: String,
    pub token: String,
    releases: Arc<Semaphore>,
    running: Option<(oneshot::Sender<()>, JoinHandle<()>)>,
}

impl Service {
    pub async fn start(token: &str) -> Self {
        Self::start_with(token, false).await
    }

    /// With `json_answers`, simple answers are plain JSON and not a stream.
    pub async fn start_with(token: &str, json_answers: bool) -> Self {
        let journal = Journal::default();
        let releases = Arc::new(Semaphore::new(0));
        let sessions = Arc::new(LocalSessionManager::default());
        let tools = Tools {
            journal: journal.clone(),
            releases: releases.clone(),
            sessions: sessions.clone(),
        };
        let config = StreamableHttpServerConfig::default()
            .with_json_response(json_answers)
            .with_sse_keep_alive(Some(Duration::from_millis(50)))
            .enforce_origin_validation();
        let mcp = StreamableHttpService::new(move || Ok(tools.clone()), sessions, config);
        let guard_state = (token.to_owned(), journal.clone());
        let router =
            axum::Router::new()
                .route_service("/mcp", mcp)
                .layer(axum::middleware::from_fn(move |request, next| {
                    let (token, journal) = guard_state.clone();
                    guard(token, journal, request, next)
                }));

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
            releases,
            running: Some((stop, thread)),
        }
    }

    /// Lets one waiting call finish.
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

    /// Ends the service with all its connections and sessions.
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
