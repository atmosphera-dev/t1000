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

/// All there is to know a client by.
#[derive(Eq, Hash, PartialEq)]
enum Identity {
    Id(String),
    /// MCP has nothing else that tells clients without an ID apart.
    Name(String),
}

/// The clients, in the order they came.
#[derive(Default)]
pub struct Clients(Mutex<HashMap<Identity, usize>>);

impl Clients {
    /// `Claude Code #2` for the second client. The number at the end is that of
    /// one client only, so no two have the same label, whatever their names are.
    pub fn label(&self, name: &str, headers: Option<&HeaderMap>) -> String {
        let identity = match headers.and_then(client_id) {
            Some(id) => Identity::Id(id.to_owned()),
            None => Identity::Name(name.to_owned()),
        };
        format!("{name} #{}", self.number(identity))
    }

    fn number(&self, identity: Identity) -> usize {
        let mut numbers = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        let next = numbers.len() + 1;
        *numbers.entry(identity).or_insert(next)
    }
}

fn client_id(headers: &HeaderMap) -> Option<&str> {
    let id = headers.get(CLIENT_ID)?.to_str().ok()?;
    (!id.is_empty() && id.len() <= LONGEST_ID).then_some(id)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn with_id(id: &str) -> HeaderMap {
        let name = axum::http::HeaderName::from_static(CLIENT_ID);
        HeaderMap::from_iter([(name, id.parse().unwrap())])
    }

    #[test]
    fn clients_with_an_id_are_told_apart_by_it() {
        let clients = Clients::default();
        assert_eq!(clients.label("a", Some(&with_id("x"))), "a #1");
        assert_eq!(clients.label("a", Some(&with_id("y"))), "a #2");
        assert_eq!(clients.label("a", Some(&with_id("x"))), "a #1");
    }

    #[test]
    fn clients_without_an_id_are_told_apart_by_their_name() {
        let clients = Clients::default();
        assert_eq!(clients.label("a", None), "a #1");
        assert_eq!(clients.label("b", None), "b #2");
        assert_eq!(clients.label("a", Some(&HeaderMap::new())), "a #1");
        for unusable in ["", &"x".repeat(LONGEST_ID + 1)] {
            assert_eq!(clients.label("a", Some(&with_id(unusable))), "a #1");
        }
    }

    #[test]
    fn no_name_makes_a_client_look_like_another() {
        let clients = Clients::default();
        let twin = clients.label("twin", Some(&with_id("x")));
        // One with the ID as its name, one with the label, one with the name.
        let mut labels = vec![twin.clone()];
        for name in ["x", &twin, "twin", "twin #1 #3"] {
            labels.push(clients.label(name, None));
        }
        labels.push(clients.label(&twin, Some(&with_id("y"))));
        let different: std::collections::HashSet<_> = labels.iter().collect();
        assert_eq!(different.len(), labels.len(), "{labels:?}");
        assert_eq!(clients.label("twin", Some(&with_id("x"))), twin);
    }
}
