// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Tells clients with the same name apart.

use std::{
    collections::HashMap,
    sync::{Mutex, PoisonError},
};

use axum::http::header::HeaderMap;

/// `t1000-mcp-stdio` sends this with every request: random, and another one in
/// each process.
const CLIENT_ID: &str = "t1000-client-id";
const LONGEST_ID: usize = 64;

/// The clients that have an ID, in the order they came.
#[derive(Default)]
pub struct Clients(Mutex<HashMap<String, usize>>);

impl Clients {
    /// `Claude Code #2` for the second client. MCP has nothing that tells clients
    /// without an ID apart, so these keep the name alone.
    pub fn label(&self, name: String, headers: Option<&HeaderMap>) -> String {
        match headers.and_then(client_id) {
            Some(id) => format!("{name} #{}", self.number(id)),
            None => name,
        }
    }

    fn number(&self, id: &str) -> usize {
        let mut numbers = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        let next = numbers.len() + 1;
        *numbers.entry(id.to_owned()).or_insert(next)
    }
}

fn client_id(headers: &HeaderMap) -> Option<&str> {
    let id = headers.get(CLIENT_ID)?.to_str().ok()?;
    (!id.is_empty() && id.len() <= LONGEST_ID).then_some(id)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn clients_with_an_id_are_numbered() {
        let clients = Clients::default();
        let label = |id: &str| {
            let headers = HeaderMap::from_iter([(
                axum::http::HeaderName::from_static(CLIENT_ID),
                id.parse().unwrap(),
            )]);
            clients.label("a".to_owned(), Some(&headers))
        };
        assert_eq!(label("x"), "a #1");
        assert_eq!(label("y"), "a #2");
        assert_eq!(label("x"), "a #1");
        for unusable in ["", &"x".repeat(LONGEST_ID + 1)] {
            assert_eq!(label(unusable), "a");
        }
        let nothing = HeaderMap::new();
        assert_eq!(clients.label("a".to_owned(), Some(&nothing)), "a");
        assert_eq!(clients.label("a".to_owned(), None), "a");
    }
}
