// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Calls T1000's commands from asynchronous code.

use serde::Deserialize;
use serde_json::Value;
use t1000_plugin::{Caller, Host, Outcome};
use tokio::sync::oneshot;

/// Runs once, on another thread, and must not block it.
pub type Done = Box<dyn FnOnce(Outcome<'_>) + Send>;

/// T1000, or a test in its place.
pub trait Core: Send + Sync + 'static {
    /// Calls a command, for the plugin itself if there is no `caller`. Drops
    /// `done` if T1000 is shutting down.
    fn call(&self, caller: Option<&Caller>, command: &str, parameters: &str, done: Done);
}

impl Core for Host {
    fn call(&self, caller: Option<&Caller>, command: &str, parameters: &str, done: Done) {
        // The error says that T1000 is shutting down, and so does the dropped
        // `done`.
        let _ = match caller {
            Some(caller) => self.call_for(caller, command, parameters, done),
            None => Host::call(self, command, parameters, done),
        };
    }
}

#[derive(Debug, Deserialize, PartialEq)]
pub struct CommandError {
    /// A short word for programs.
    pub code: String,
    /// What to do about it.
    pub message: String,
    pub details: Option<Value>,
}

/// Calls a command and waits for its result, an object. If this is dropped, the
/// command goes on and its result goes nowhere.
pub async fn run(
    core: &dyn Core,
    caller: Option<&Caller>,
    command: &str,
    parameters: &str,
) -> Result<Value, CommandError> {
    let (sender, receiver) = oneshot::channel();
    let done = move |outcome: Outcome<'_>| {
        let _ = sender.send(outcome.map(str::to_owned).map_err(str::to_owned));
    };
    core.call(caller, command, parameters, Box::new(done));
    match receiver.await {
        Ok(Ok(result)) => serde_json::from_str(&result).map_err(|error| unreadable(&error)),
        Ok(Err(error)) => {
            Err(serde_json::from_str(&error).unwrap_or_else(|error| unreadable(&error)))
        }
        Err(_) => Err(CommandError {
            code: "shutting-down".to_owned(),
            message: "T1000 is shutting down. Its sessions are gone; when it runs again, open \
                      a new one."
                .to_owned(),
            details: None,
        }),
    }
}

fn unreadable(error: &serde_json::Error) -> CommandError {
    CommandError {
        code: "failed".to_owned(),
        message: format!("T1000 gave an answer that is not as expected: {error}"),
        details: None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    /// Answers with this, or not at all.
    struct Fixed(Option<Result<&'static str, &'static str>>);

    impl Core for Fixed {
        fn call(&self, _: Option<&Caller>, command: &str, parameters: &str, done: Done) {
            assert_eq!((command, parameters), ("a.b", "{}"));
            if let Some(outcome) = self.0 {
                done(outcome);
            }
        }
    }

    async fn run_with(
        outcome: Option<Result<&'static str, &'static str>>,
    ) -> Result<Value, CommandError> {
        run(&Fixed(outcome), None, "a.b", "{}").await
    }

    #[tokio::test]
    async fn gives_results_and_errors() {
        assert_eq!(run_with(Some(Ok(r#"{"a":1}"#))).await, Ok(json!({"a": 1})));
        let error = r#"{"code":"no-disk","message":"Buy one.","details":[1]}"#;
        assert_eq!(
            run_with(Some(Err(error))).await,
            Err(CommandError {
                code: "no-disk".to_owned(),
                message: "Buy one.".to_owned(),
                details: Some(json!([1])),
            })
        );
        let error = run_with(Some(Err(r#"{"code":"a","message":"B."}"#))).await;
        assert_eq!(error.unwrap_err().details, None);
    }

    #[tokio::test]
    async fn call_that_is_not_taken_ends_as_shutting_down() {
        assert_eq!(run_with(None).await.unwrap_err().code, "shutting-down");
    }

    #[tokio::test]
    async fn unreadable_answers_are_errors() {
        for outcome in [Ok("{"), Err("{}")] {
            assert_eq!(run_with(Some(outcome)).await.unwrap_err().code, "failed");
        }
    }
}
