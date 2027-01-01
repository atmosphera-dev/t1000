// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The MCP server: Streamable HTTP on one address, for holders of the token.

use std::{
    net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr, TcpListener},
    sync::{Arc, Mutex, PoisonError},
    time::Duration,
};

use axum::{
    Router,
    body::Body,
    extract::{Request, State},
    http::{
        StatusCode,
        header::{AUTHORIZATION, HeaderMap, USER_AGENT, WWW_AUTHENTICATE},
        request::Parts,
    },
    middleware::{Next, from_fn_with_state},
    response::{IntoResponse, Response},
    routing::get,
    serve::ListenerExt,
};
use rmcp::{
    ErrorData, RoleServer, ServerHandler,
    model::{
        CallToolRequestParams, CallToolResponse, Implementation, ListToolsResult,
        PaginatedRequestParams, ServerCapabilities, ServerConfig,
    },
    service::RequestContext,
    transport::streamable_http_server::{
        StreamableHttpServerConfig, StreamableHttpService, session::never::NeverSessionManager,
    },
};
use serde_json::Value;
use t1000_plugin::{Caller, CallerKind};
use tokio::{
    runtime::{Builder, Runtime},
    task::JoinHandle,
    time::{sleep, timeout},
};
use tokio_util::sync::CancellationToken;

use crate::{
    clients::Clients,
    core::{CommandError, Core, run},
    presence::body_until,
    result::{describe_error, describe_result},
    settings::Settings,
    tools::Tools,
};

const INSTRUCTIONS: &str = include_str!("instructions.txt");
const PATH: &str = "/mcp";
/// Below the address of the service: `t1000-mcp-stdio` keeps a request to it open.
const PRESENCE_PATH: &str = "/mcp/presence";
/// How long a client may be away before it counts as gone: its network may have
/// failed for a moment.
const ABSENCE: Duration = if cfg!(test) {
    Duration::ZERO
} else {
    Duration::from_secs(60)
};
/// As much as `t1000-mcp-stdio` relays.
const REQUEST_LIMIT: usize = 64 * 1024 * 1024;
/// How long answers may take to leave when T1000 stops. Every call has its answer
/// by then, so only a client that does not read needs this.
const LEAVE_TIMEOUT: Duration = Duration::from_secs(2);

/// Runs on threads of its own.
pub struct Server {
    runtime: Runtime,
    url: String,
    serving: JoinHandle<()>,
    /// Takes no new connections and lets the open ones finish.
    closing: CancellationToken,
    /// Ends the streams that would stay open.
    ending: CancellationToken,
}

impl Server {
    pub fn start(core: impl Core, settings: &Settings, token: String) -> Result<Self, String> {
        let (listener, address) = listen(&settings.listen, settings.port)?;
        let runtime = Builder::new_multi_thread()
            .worker_threads(2)
            .thread_name("t1000-mcp")
            .enable_all()
            .build()
            .map_err(|error| format!("cannot start threads: {error}"))?;
        let closing = CancellationToken::new();
        let ending = CancellationToken::new();
        let router = router(core, settings, token, &closing, ending.clone());
        let entered = runtime.enter();
        let listener = tokio::net::TcpListener::from_std(listener)
            .map_err(|error| format!("cannot use the socket: {error}"))?
            // Without this, the end of a short answer can wait for the client.
            .tap_io(|connection| drop(connection.set_nodelay(true)));
        drop(entered);
        let closed = closing.clone().cancelled_owned();
        let serving = runtime.spawn(async move {
            // This only returns when it is told to.
            let _ = axum::serve(listener, router)
                .with_graceful_shutdown(closed)
                .await;
        });
        Ok(Self {
            runtime,
            url: format!("http://{}{PATH}", reachable(address)),
            serving,
            closing,
            ending,
        })
    }

    /// Where programs on this machine reach it.
    pub fn url(&self) -> &str {
        &self.url
    }

    /// Lets the answers leave, then ends everything.
    pub fn stop(mut self) {
        self.closing.cancel();
        let serving = &mut self.serving;
        self.runtime.block_on(async {
            if timeout(LEAVE_TIMEOUT, &mut *serving).await.is_err() {
                self.ending.cancel();
                let _ = timeout(LEAVE_TIMEOUT, serving).await;
            }
        });
        self.runtime.shutdown_timeout(LEAVE_TIMEOUT);
    }
}

fn listen(name: &str, port: u16) -> Result<(TcpListener, SocketAddr), String> {
    let open = || {
        let listener = TcpListener::bind((name, port))?;
        listener.set_nonblocking(true)?;
        let address = listener.local_addr()?;
        Ok((listener, address))
    };
    open().map_err(|error: std::io::Error| {
        format!(
            "cannot listen on {name}, port {port}: {error}. Change mcp.listen or mcp.port in \
             the configuration"
        )
    })
}

/// A program cannot connect to "all addresses".
fn reachable(mut address: SocketAddr) -> SocketAddr {
    if address.ip().is_unspecified() {
        address.set_ip(match address.ip() {
            IpAddr::V4(_) => Ipv4Addr::LOCALHOST.into(),
            IpAddr::V6(_) => Ipv6Addr::LOCALHOST.into(),
        });
    }
    address
}

fn router(
    core: impl Core,
    settings: &Settings,
    token: String,
    closing: &CancellationToken,
    ending: CancellationToken,
) -> Router {
    let shared = Arc::new(Shared {
        core: Box::new(core),
        tools: Mutex::default(),
        clients: Clients::default(),
    });
    let presence = Presences {
        shared: shared.clone(),
        closing: closing.clone(),
    };
    let agent_side = AgentSide(shared);
    let config = StreamableHttpServerConfig::default()
        .with_legacy_session_mode(false)
        .with_allowed_hosts(settings.allowed_hosts())
        .with_allowed_origins(settings.origins.clone())
        .enforce_origin_validation()
        .with_max_request_body_bytes(REQUEST_LIMIT)
        .with_cancellation_token(ending);
    let service = StreamableHttpService::new(
        move || Ok(agent_side.clone()),
        Arc::new(NeverSessionManager::default()),
        config,
    );
    Router::new()
        .route_service(PATH, service)
        .route(PRESENCE_PATH, get(stay).with_state(presence))
        .layer(from_fn_with_state(Arc::from(token), require_token))
}

#[derive(Clone)]
struct Presences {
    shared: Arc<Shared>,
    closing: CancellationToken,
}

/// Answers for as long as the client is there.
async fn stay(State(presence): State<Presences>, headers: HeaderMap) -> Result<Body, StatusCode> {
    let Presences { shared, closing } = presence;
    let client = shared.clients.arrive(&headers);
    let client = client.ok_or(StatusCode::BAD_REQUEST)?;
    let ended = CancellationToken::new();
    let body = body_until(closing.clone(), ended.clone());
    tokio::spawn(async move {
        ended.cancelled().await;
        let Some(departure) = shared.clients.part(&client) else {
            return; // It has another one.
        };
        tokio::select! {
            biased;
            () = closing.cancelled() => return,
            () = sleep(ABSENCE) => {}
        }
        while let Some(label) = shared.clients.take_gone(&departure) {
            let caller = Caller {
                label,
                kind: CallerKind::Agent,
            };
            // The only thing that can go wrong is that T1000 shuts down.
            let _ = run(&*shared.core, Some(&caller), "caller.leave", "{}").await;
        }
    });
    Ok(body)
}

async fn require_token(State(token): State<Arc<str>>, request: Request, next: Next) -> Response {
    if has_token(request.headers(), &token) {
        return next.run(request).await;
    }
    (
        StatusCode::UNAUTHORIZED,
        [(WWW_AUTHENTICATE, "Bearer")],
        "T1000 needs its access token, as \"Authorization: Bearer TOKEN\". Programs of the same \
         user find it in $XDG_RUNTIME_DIR/t1000/mcp.json.\n",
    )
        .into_response()
}

fn has_token(headers: &HeaderMap, token: &str) -> bool {
    let given = headers
        .get(AUTHORIZATION)
        .and_then(|value| value.to_str().ok())
        .and_then(|value| value.split_once(' '));
    given.is_some_and(|(scheme, given)| {
        scheme.eq_ignore_ascii_case("bearer") && is_same_secret(given.trim(), token)
    })
}

/// Takes as long for a nearly right secret as for a wrong one.
fn is_same_secret(given: &str, secret: &str) -> bool {
    let pairs = given.bytes().zip(secret.bytes());
    let difference = pairs.fold(0, |all, (a, b)| std::hint::black_box(all | (a ^ b)));
    given.len() == secret.len() && difference == 0
}

/// What agents talk to. Every request gets a copy.
#[derive(Clone)]
struct AgentSide(Arc<Shared>);

struct Shared {
    core: Box<dyn Core>,
    /// As of the last `command.list`. Commands never change or go away, so only a
    /// tool that is not in here is worth another look.
    tools: Mutex<Arc<Tools>>,
    clients: Clients,
}

impl Shared {
    fn known_tools(&self) -> Arc<Tools> {
        let tools = self.tools.lock();
        tools.unwrap_or_else(PoisonError::into_inner).clone()
    }

    async fn read_tools(&self) -> Result<Arc<Tools>, CommandError> {
        let list = run(&*self.core, None, "command.list", "{}").await?;
        let tools = Tools::from_command_list(list).map_err(|error| CommandError {
            code: "failed".to_owned(),
            message: format!("T1000 gave a list of commands that is not as expected: {error}"),
            details: None,
            events: None,
        })?;
        let tools = Arc::new(tools);
        *self.tools.lock().unwrap_or_else(PoisonError::into_inner) = tools.clone();
        Ok(tools)
    }

    async fn tools_with(&self, name: &str) -> Result<Arc<Tools>, CommandError> {
        let known = self.known_tools();
        if known.contains(name) {
            Ok(known)
        } else {
            self.read_tools().await
        }
    }

    async fn call(
        &self,
        caller: &Caller,
        request: CallToolRequestParams,
    ) -> Result<CallToolResponse, ErrorData> {
        let tools = match self.tools_with(&request.name).await {
            Ok(tools) => tools,
            Err(error) => return Ok(describe_error(error, &self.known_tools()).into()),
        };
        if !tools.contains(&request.name) {
            let message = format!(
                "There is no tool {:?}. List the tools again to see what there is.",
                request.name
            );
            return Err(ErrorData::invalid_params(message, None));
        }
        let (command, arguments) =
            match tools.resolve(&request.name, request.arguments.unwrap_or_default()) {
                Ok(resolved) => resolved,
                Err(message) => {
                    return Ok(describe_error(
                        CommandError {
                            code: "bad-parameters".to_owned(),
                            message,
                            details: None,
                            events: None,
                        },
                        &tools,
                    )
                    .into());
                }
            };
        let context = tools.call_context(&command, &arguments);
        let parameters = Value::Object(arguments).to_string();
        let result = run(&*self.core, Some(caller), &command, &parameters).await;
        Ok(match result {
            Ok(result) => describe_result(result, &tools),
            Err(error) => describe_error(in_action_context(error, context.as_deref()), &tools),
        }
        .into())
    }
}

/// Core validation still owns types, nested fields and bounds. Keep its exact
/// explanation, but identify the merged action that selected that schema.
fn in_action_context(mut error: CommandError, context: Option<&str>) -> CommandError {
    if error.code == "bad-parameters"
        && let Some(context) = context
    {
        error.message = format!("{context}: {}", error.message);
    }
    error
}

impl ServerHandler for AgentSide {
    fn get_info(&self) -> ServerConfig {
        let version = env!("CARGO_PKG_VERSION");
        ServerConfig::new(ServerCapabilities::builder().enable_tools().build())
            .with_server_info(Implementation::new("t1000", version).with_title("T1000"))
            .with_instructions(INSTRUCTIONS)
    }

    async fn list_tools(
        &self,
        _: Option<PaginatedRequestParams>,
        _: RequestContext<RoleServer>,
    ) -> Result<ListToolsResult, ErrorData> {
        match self.0.read_tools().await {
            Ok(tools) => Ok(ListToolsResult::with_all_items(tools.list())),
            Err(error) => Err(ErrorData::internal_error(error.message, None)),
        }
    }

    async fn call_tool(
        &self,
        request: CallToolRequestParams,
        context: RequestContext<RoleServer>,
    ) -> Result<CallToolResponse, ErrorData> {
        let caller = caller_of(&context, &self.0.clients);
        tokio::select! {
            response = self.0.call(&caller, request) => response,
            // The agent does not wait any more, so nobody reads this.
            () = context.ct.cancelled() => Err(ErrorData::internal_error("cancelled", None)),
        }
    }
}

/// Since 2026-07-28 every request names the client. Older clients say it only in
/// `initialize`, and the requests after that show no more than their `User-Agent`.
/// `t1000-mcp-stdio` puts the client's name there.
fn caller_of(context: &RequestContext<RoleServer>, clients: &Clients) -> Caller {
    let client = context.meta.client_info().map(|client| client.name);
    let headers = context
        .extensions
        .get::<Parts>()
        .map(|parts| &parts.headers);
    let name = client
        .or_else(|| headers.and_then(user_agent_name))
        .filter(|name| !name.is_empty())
        .unwrap_or_else(|| "mcp-client".to_owned());
    Caller {
        label: clients.label(&name, headers),
        kind: CallerKind::Agent,
    }
}

/// `Claude Code` of `Claude Code/2.1 (cli)`.
fn user_agent_name(headers: &HeaderMap) -> Option<String> {
    let agent = String::from_utf8_lossy(headers.get(USER_AGENT)?.as_bytes());
    let name = agent.split('/').next()?.trim();
    (!name.is_empty()).then(|| name.to_owned())
}

#[cfg(test)]
mod tests;
