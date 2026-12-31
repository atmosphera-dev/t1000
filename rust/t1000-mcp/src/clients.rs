// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Tells clients with the same name apart, and knows which ones are still there.

use std::{
    collections::{BTreeSet, HashMap},
    sync::{Mutex, MutexGuard, PoisonError},
};

use axum::http::header::HeaderMap;

/// `t1000-mcp-stdio` sends this with every request: random, and another one in
/// each process.
const CLIENT_ID: &str = "t1000-client-id";
const LONGEST_ID: usize = 64;

/// All there is to know a client by.
#[derive(Clone, Debug, Eq, Hash, PartialEq)]
pub enum Identity {
    Id(String),
    /// MCP has nothing else that tells clients without an ID apart.
    Name(String),
}

struct Client {
    number: usize,
    /// All it was called by since it came, or came back.
    labels: BTreeSet<String>,
    /// How many connections it holds open to say that it is there.
    presences: usize,
    /// How often the last of them has ended.
    departures: usize,
}

/// One time that a client went away. It does not count any more once the client
/// has come back, also if it goes away again.
#[derive(Debug)]
pub struct Departure {
    identity: Identity,
    number: usize,
}

/// The clients, in the order they came.
#[derive(Default)]
pub struct Clients(Mutex<HashMap<Identity, Client>>);

impl Clients {
    /// `Claude Code #2` for the second client. The number at the end is that of
    /// one client only, so no two have the same label, whatever their names are.
    pub fn label(&self, name: &str, headers: Option<&HeaderMap>) -> String {
        let identity = match headers.and_then(client_id) {
            Some(id) => Identity::Id(id.to_owned()),
            None => Identity::Name(name.to_owned()),
        };
        let mut clients = self.lock();
        let client = find(&mut clients, identity);
        let label = format!("{name} #{}", client.number);
        client.labels.insert(label.clone());
        label
    }

    /// The client opens a connection that lasts as long as it does. Only one with
    /// an ID can: a name says nothing about who is still there.
    pub fn arrive(&self, headers: &HeaderMap) -> Option<Identity> {
        let identity = Identity::Id(client_id(headers)?.to_owned());
        find(&mut self.lock(), identity.clone()).presences += 1;
        Some(identity)
    }

    /// Such a connection has ended. The answer is for the last one.
    pub fn part(&self, identity: &Identity) -> Option<Departure> {
        let mut clients = self.lock();
        let client = clients.get_mut(identity)?;
        client.presences -= 1;
        (client.presences == 0).then(|| {
            client.departures += 1;
            Departure {
                identity: identity.clone(),
                number: client.departures,
            }
        })
    }

    /// The next label of a client that has not come back since then, each once. Ask
    /// right before saying that it is gone.
    pub fn take_gone(&self, departure: &Departure) -> Option<String> {
        let mut clients = self.lock();
        let client = clients.get_mut(&departure.identity)?;
        let is_gone = client.presences == 0 && client.departures == departure.number;
        is_gone.then(|| client.labels.pop_first()).flatten()
    }

    fn lock(&self) -> MutexGuard<'_, HashMap<Identity, Client>> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

fn find(clients: &mut HashMap<Identity, Client>, identity: Identity) -> &mut Client {
    let number = clients.len() + 1;
    clients.entry(identity).or_insert(Client {
        number,
        labels: BTreeSet::new(),
        presences: 0,
        departures: 0,
    })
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
    fn client_is_gone_when_its_last_connection_has_ended() {
        let clients = Clients::default();
        let headers = with_id("x");
        let first = clients.arrive(&headers).unwrap();
        clients.label("a", Some(&headers));
        clients.label("b", Some(&headers));
        let second = clients.arrive(&headers).unwrap();
        assert!(clients.part(&first).is_none(), "it is still there");
        let gone = clients.part(&second).unwrap();
        assert_eq!(clients.take_gone(&gone).as_deref(), Some("a #1"));
        assert_eq!(clients.take_gone(&gone).as_deref(), Some("b #1"));
        assert_eq!(clients.take_gone(&gone), None, "each once");
        assert_eq!(clients.label("a", Some(&headers)), "a #1");
        assert!(clients.take_gone(&gone).is_some(), "it was used again");
    }

    #[test]
    fn a_client_that_has_come_back_is_not_gone() {
        let clients = Clients::default();
        let headers = with_id("x");
        for name in ["a", "b", "c"] {
            clients.label(name, Some(&headers));
        }
        let client = clients.arrive(&headers).unwrap();
        let first = clients.part(&client).unwrap();
        assert!(clients.take_gone(&first).is_some());
        clients.arrive(&headers).unwrap();
        assert_eq!(clients.take_gone(&first), None, "in the middle of it");
        let second = clients.part(&client).unwrap();
        assert_eq!(clients.take_gone(&first), None, "its time is over");
        assert!(clients.take_gone(&second).is_some());
    }

    #[test]
    fn client_without_an_id_cannot_say_that_it_is_there() {
        let clients = Clients::default();
        assert_eq!(clients.arrive(&HeaderMap::new()), None);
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
