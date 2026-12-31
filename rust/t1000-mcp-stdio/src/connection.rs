// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Sends single HTTP requests to the service.

use std::{fs::File, io::Read, time::Duration};

use reqwest::{
    Client, Response, StatusCode, Url,
    header::{ACCEPT, AUTHORIZATION, CONTENT_TYPE, HeaderMap, HeaderName, HeaderValue},
    redirect::Policy,
};
use tokio::{
    sync::OnceCell,
    time::{sleep, timeout},
};

use crate::{failure::Failure, service::ServiceSource};

/// `t1000-mcp` reads it.
const CLIENT_ID: HeaderName = HeaderName::from_static("t1000-client-id");
const CONNECT_TIMEOUT: Duration = Duration::from_secs(10);
/// Below the address of the service. A request there stays open.
const PRESENCE_PATH: &str = "presence";
/// The service sends something three times in this time.
const SILENCE_LIMIT: Duration = Duration::from_secs(60);
const RETRY_DELAY: Duration = Duration::from_secs(10);
/// How much of an error page to quote.
const QUOTED_CHARACTERS: usize = 200;

pub struct Connection {
    source: ServiceSource,
    /// For `http` addresses. It loads no certificates, so it also works on a
    /// machine that has none.
    plain: Client,
    secure: OnceCell<Client>,
    /// Tells T1000 which requests are from this process, since two clients may
    /// have the same name. Nothing if there are no random numbers.
    id: Option<HeaderValue>,
}

fn random_id() -> Option<HeaderValue> {
    let mut bytes = [0; 16];
    File::open("/dev/urandom")
        .and_then(|mut source| source.read_exact(&mut bytes))
        .ok()?;
    let text: String = bytes.iter().map(|byte| format!("{byte:02x}")).collect();
    HeaderValue::from_str(&text).ok()
}

impl Connection {
    pub fn new(source: ServiceSource) -> reqwest::Result<Self> {
        Ok(Self {
            source,
            plain: client_builder().tls_certs_only([]).build()?,
            secure: OnceCell::new(),
            id: random_id(),
        })
    }

    /// Sends one JSON-RPC message.
    pub async fn post(&self, mut headers: HeaderMap, body: String) -> Result<Response, Failure> {
        headers.insert(CONTENT_TYPE, HeaderValue::from_static("application/json"));
        let accept = HeaderValue::from_static("application/json, text/event-stream");
        headers.insert(ACCEPT, accept);
        headers.extend(self.id_header());
        let service = self.source.find()?;
        self.client_for(&service.url)
            .await?
            .post(service.url)
            .headers(headers)
            .header(AUTHORIZATION, service.authorization)
            .body(body)
            .send()
            .await
            .map_err(|error| self.explain(&error))
    }

    /// Keeps a request open for as long as this program runs. When it ends, in
    /// whatever way, T1000 knows that the client is gone. Says nothing if it does
    /// not work: the next message of the client will.
    pub async fn stay(&self) {
        while self.id.is_some() {
            let _ = self.stay_once().await;
            sleep(RETRY_DELAY).await;
        }
    }

    async fn stay_once(&self) -> Result<(), Failure> {
        let mut service = self.source.find()?;
        if let Ok(mut path) = service.url.path_segments_mut() {
            path.pop_if_empty().push(PRESENCE_PATH);
        }
        let request = self
            .client_for(&service.url)
            .await?
            .get(service.url)
            .header(AUTHORIZATION, service.authorization)
            .headers(self.id_header());
        let lost = |_| connection_lost();
        // Whoever takes the connection and then says nothing is not there either.
        let answer = timeout(SILENCE_LIMIT, request.send()).await;
        let mut response = answer.map_err(|_| connection_lost())?.map_err(lost)?;
        while let Ok(received) = timeout(SILENCE_LIMIT, response.chunk()).await {
            if received.map_err(lost)?.is_none() {
                break;
            }
        }
        Ok(())
    }

    fn id_header(&self) -> HeaderMap {
        let id = self.id.iter().map(|id| (CLIENT_ID, id.clone()));
        id.collect()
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
    fn every_process_has_an_id_of_its_own() {
        let id = random_id().unwrap();
        assert_eq!(id.len(), 32);
        assert_ne!(random_id().unwrap(), id);
    }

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
