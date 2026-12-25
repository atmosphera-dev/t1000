// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The plugin of `tests/plugins/visit.c` in Rust, as an example and for the
//! tests. Its command `visit-rust.run` goes to a URL in a session of its own and
//! returns what `tab.goto` did. If its configuration has a `url`, it goes there
//! at the start and logs the result.

use serde_json::{Value, json};
use t1000_plugin::{
    Audience, Call, Host, Outcome, PageUse, Plugin, Problem, error_json, export_plugin,
};

/// Gets the outcome of a visit.
type Done = Box<dyn FnOnce(Outcome<'_>) + Send>;

/// Calls `command`. `next` gets its result and `done`. If the command cannot be
/// called or fails, `done` gets that instead.
fn call_next(
    host: Host,
    command: &str,
    parameters: Value,
    done: Done,
    next: impl FnOnce(Value, Done) + Send + 'static,
) {
    let called = host.call(command, &parameters.to_string(), |outcome| match outcome {
        Ok(result) => next(serde_json::from_str(result).unwrap_or_default(), done),
        Err(error) => done(Err(error)),
    });
    if let Err(error) = called {
        // The completion is gone, and `done` with it. This only happens while
        // T1000 is shutting down, when nobody waits for a visit any more.
        host.log_warning(&format!("{command}: {error}"));
    }
}

/// Goes to `url` in a new session, closes it, and gives `done` what `tab.goto`
/// did.
fn visit(host: Host, url: String, done: Done) {
    let name = json!({"name": "visit-rust"});
    call_next(host, "session.open", name, done, move |opened, done| {
        let session = json!({"session": opened["session"]});
        let close = session.clone();
        // Once there is a session, every way out closes it first.
        let finish: Done = Box::new(move |outcome| {
            let outcome = outcome.map(str::to_owned).map_err(str::to_owned);
            let answer = move |_: Outcome<'_>| {
                done(outcome.as_deref().map_err(String::as_str));
            };
            if let Err(error) = host.call("session.close", &close.to_string(), answer) {
                host.log_warning(&format!("session.close: {error}"));
            }
        });
        call_next(host, "tab.open", session, finish, move |tab, finish| {
            let page = json!({"tab": tab["tab"], "url": url});
            call_next(host, "tab.goto", page, finish, |result, finish| {
                finish(Ok(&result.to_string()));
            });
        });
    });
}

struct Visit {
    host: Host,
    config: Value,
}

impl Plugin for Visit {
    const ID: &str = "visit-rust";
    const VERSION: &str = "1.0";

    fn create(host: Host, config: &str) -> Result<Self, Problem> {
        let config = serde_json::from_str(config)?;
        Ok(Self { host, config })
    }

    fn start(&mut self) -> Result<(), Problem> {
        let host = self.host;
        host.subscribe("session.")?;
        host.subscribe("tab.")?;
        let schema = json!({
            "type": "object",
            "properties": {"url": {"type": "string"}},
            "required": ["url"],
            "additionalProperties": false
        });
        host.register_command(
            "visit-rust.run",
            "Goes to a URL in a session of its own.",
            &schema.to_string(),
            Audience::Agents,
            PageUse::None,
        )?;
        if let Some(url) = self.config["url"].as_str() {
            let report: Done = Box::new(move |outcome| match outcome {
                Ok(result) => host.log_info(&format!("visited: result {result}")),
                Err(error) => host.log_info(&format!("visited: error {error}")),
            });
            visit(host, url.to_owned(), report);
        }
        Ok(())
    }

    fn stop(self) {
        self.host.log_info("stopped");
    }

    fn on_event(&mut self, name: &str, json: &str) {
        self.host.log_info(&format!("event: {name} {json}"));
    }

    fn on_command(&mut self, _command: &str, parameters: &str, call: Call) {
        let parameters: Value = serde_json::from_str(parameters).unwrap_or_default();
        let Some(url) = parameters["url"].as_str() else {
            let _ = call.reply(Err(&error_json("bad-parameters", "Give a url.")));
            return;
        };
        let answer: Done = Box::new(|outcome| {
            let _ = call.reply(outcome);
        });
        visit(self.host, url.to_owned(), answer);
    }
}

export_plugin!(Visit);
