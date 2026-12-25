// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Sends single HTTP requests to the service.

use std::time::Duration;

use reqwest::{
    Client, Method, Response, StatusCode, Url,
    header::{ACCEPT, AUTHORIZATION, CONTENT_TYPE, HeaderMap, HeaderValue},
    redirect::Policy,
};
use tokio::sync::OnceCell;

use crate::{failure::Failure, headers::LAST_EVENT_ID, service::ServiceSource};

const CONNECT_TIMEOUT: Duration = Duration::from_secs(10);
/// How much of an error page to quote.
const QUOTED_CHARACTERS: usize = 200;

pub struct Connection {
    source: ServiceSource,
    /// For `http` addresses. It loads no certificates, so it also works on a
    /// machine that has none.
    plain: Client,
    secure: OnceCell<Client>,
}

impl Connection {
    pub fn new(source: ServiceSource) -> reqwest::Result<Self> {
        Ok(Self {
            source,
            plain: client_builder().tls_certs_only([]).build()?,
            secure: OnceCell::new(),
        })
    }

    /// Sends one JSON-RPC message.
    pub async fn post(&self, mut headers: HeaderMap, body: String) -> Result<Response, Failure> {
        headers.insert(CONTENT_TYPE, HeaderValue::from_static("application/json"));
        let accept = HeaderValue::from_static("application/json, text/event-stream");
        headers.insert(ACCEPT, accept);
        self.send(Method::POST, headers, body).await
    }

    /// Opens a stream of messages, or goes on with one after an event.
    pub async fn listen(
        &self,
        mut headers: HeaderMap,
        last_event_id: Option<&str>,
    ) -> Result<Response, Failure> {
        headers.insert(ACCEPT, HeaderValue::from_static("text/event-stream"));
        if let Some(id) = last_event_id.and_then(|id| HeaderValue::from_str(id).ok()) {
            headers.insert(LAST_EVENT_ID, id);
        }
        self.send(Method::GET, headers, String::new()).await
    }

    pub async fn delete(&self, headers: HeaderMap) -> Result<Response, Failure> {
        self.send(Method::DELETE, headers, String::new()).await
    }

    async fn send(
        &self,
        method: Method,
        headers: HeaderMap,
        body: String,
    ) -> Result<Response, Failure> {
        let service = self.source.find()?;
        self.client_for(&service.url)
            .await?
            .request(method, service.url)
            .headers(headers)
            .header(AUTHORIZATION, service.authorization)
            .body(body)
            .send()
            .await
            .map_err(|error| self.explain(&error))
    }

    async fn client_for(&self, url: &Url) -> Result<&Client, Failure> {
        if url.scheme() == "http" {
            return Ok(&self.plain);
        }
        self.secure
            .get_or_try_init(|| async { client_builder().build() })
            .await
            .map_err(|error| Failure::not_delivered(format!("Cannot use TLS: {}", cause(&error))))
    }

    fn explain(&self, error: &reqwest::Error) -> Failure {
        if !error.is_connect() {
            return connection_lost();
        }
        let failure = self.source.not_running();
        match self.source {
            ServiceSource::Published(_) => failure,
            ServiceSource::Given { .. } => {
                Failure::not_delivered(format!("{} ({})", failure.message, cause(error)))
            }
        }
    }
}

/// Each message gets its own connection. A kept one could turn out to be dead
/// only after a message was written to it, and then nobody knows whether the
/// service got it. Proxies and redirects would carry the token elsewhere.
fn client_builder() -> reqwest::ClientBuilder {
    Client::builder()
        .connect_timeout(CONNECT_TIMEOUT)
        .pool_max_idle_per_host(0)
        .no_proxy()
        .redirect(Policy::none())
}

/// The innermost error says what happened; the outer ones quote the address.
fn cause(error: &dyn std::error::Error) -> String {
    let mut innermost = error;
    while let Some(source) = innermost.source() {
        innermost = source;
    }
    innermost.to_string()
}

pub fn connection_lost() -> Failure {
    Failure::no_answer(
        "The connection to T1000 broke before the answer came. \
         T1000 may have carried out the request.",
    )
}

/// Explains an answer that is no JSON-RPC message.
pub fn refusal(status: StatusCode, body: &str) -> Failure {
    if status == StatusCode::UNAUTHORIZED {
        return Failure::not_delivered(
            "T1000 did not accept the access token. \
             If you use --token-file, put the current token into that file.",
        );
    }
    let quoted: String = body.trim().chars().take(QUOTED_CHARACTERS).collect();
    let separator = if quoted.is_empty() { "" } else { ": " };
    Failure::no_answer(format!(
        "T1000 gave no usable answer (HTTP {}){separator}{quoted}",
        status.as_u16()
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn refusal_says_what_to_do_about_a_wrong_token() {
        let failure = refusal(StatusCode::UNAUTHORIZED, "no");
        assert!(failure.message.contains("access token"));
    }

    #[test]
    fn refusal_quotes_the_start_of_the_body() {
        let failure = refusal(StatusCode::FORBIDDEN, &format!(" {}\n", "é".repeat(300)));
        let expected = format!("(HTTP 403): {}", "é".repeat(200));
        assert!(failure.message.ends_with(&expected), "{}", failure.message);
        let failure = refusal(StatusCode::BAD_GATEWAY, "");
        assert!(failure.message.ends_with("(HTTP 502)"));
    }
}
