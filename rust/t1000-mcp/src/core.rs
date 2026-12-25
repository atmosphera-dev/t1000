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
    /// Calls a command, for the plugin itself if there is no `caller`. Returns the
    /// number of the call. If T1000 is shutting down, drops `done` and returns
    /// nothing.
    fn call(
        &self,
        caller: Option<&Caller>,
        command: &str,
        parameters: &str,
        done: Done,
    ) -> Option<u64>;

    /// Nobody waits for the answer to this call any more.
    fn cancel(&self, call: u64);
}

impl Core for Host {
    fn call(
        &self,
        caller: Option<&Caller>,
        command: &str,
        parameters: &str,
        done: Done,
    ) -> Option<u64> {
        // The only error is that T1000 is shutting down.
        match caller {
            Some(caller) => self.call_for(caller, command, parameters, done),
            None => Host::call(self, command, parameters, done),
        }
        .ok()
    }

    fn cancel(&self, call: u64) {
        // It may be too late, and then there is nothing to cancel.
        let _ = Host::cancel(self, call);
    }
}

#[derive(Debug, Deserialize, PartialEq)]
pub struct CommandError {
    /// A short word for programs.
    pub code: String,
    /// What to do about it.
    pub message: String,
    pub details: Option<Value>,
    /// What happened in the session since the agent's last call.
    pub events: Option<Value>,
}

/// Cancels a call if it is dropped before the answer is there.
struct Waiting<'a> {
    core: &'a dyn Core,
    call: Option<u64>,
}

impl Drop for Waiting<'_> {
    fn drop(&mut self) {
        if let Some(call) = self.call {
            self.core.cancel(call);
        }
    }
}

/// Calls a command and waits for its result, an object. If this is dropped, the
/// call is cancelled.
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
    let mut waiting = Waiting {
        core,
        call: core.call(caller, command, parameters, Box::new(done)),
    };
    let answer = receiver.await;
    waiting.call = None;
    match answer {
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
            events: None,
        }),
    }
}

fn unreadable(error: &serde_json::Error) -> CommandError {
    CommandError {
        code: "failed".to_owned(),
        message: format!("T1000 gave an answer that is not as expected: {error}"),
        details: None,
        events: None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    /// Answers with this, or not at all.
    struct Fixed(Option<Result<&'static str, &'static str>>);

    impl Core for Fixed {
        fn call(
            &self,
            _: Option<&Caller>,
            command: &str,
            parameters: &str,
            done: Done,
        ) -> Option<u64> {
            assert_eq!((command, parameters), ("a.b", "{}"));
            done(self.0?);
            Some(1)
        }
        fn cancel(&self, _: u64) {
            panic!("it had an answer");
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
        let error = r#"{"code":"no-disk","message":"Buy one.","details":[1],"events":[2]}"#;
        assert_eq!(
            run_with(Some(Err(error))).await,
            Err(CommandError {
                code: "no-disk".to_owned(),
                message: "Buy one.".to_owned(),
                details: Some(json!([1])),
                events: Some(json!([2])),
            })
        );
        let error = run_with(Some(Err(r#"{"code":"a","message":"B."}"#))).await;
        let error = error.unwrap_err();
        assert_eq!((error.details, error.events), (None, None));
    }

    #[tokio::test]
    async fn call_that_is_not_taken_ends_as_shutting_down() {
        assert_eq!(run_with(None).await.unwrap_err().code, "shutting-down");
    }

    /// Notes what is cancelled, and never answers.
    #[derive(Default)]
    struct Silent(std::sync::Mutex<(Vec<Done>, Vec<u64>)>);

    impl Core for Silent {
        fn call(&self, _: Option<&Caller>, _: &str, _: &str, done: Done) -> Option<u64> {
            self.0.lock().unwrap().0.push(done);
            Some(5)
        }
        fn cancel(&self, call: u64) {
            self.0.lock().unwrap().1.push(call);
        }
    }

    #[tokio::test]
    async fn call_that_nobody_waits_for_is_cancelled() {
        let core = Silent::default();
        {
            let mut call = std::pin::pin!(run(&core, None, "a.b", "{}"));
            assert!(poll_once(call.as_mut()).await.is_none());
        }
        assert_eq!(core.0.lock().unwrap().1, [5]);
    }

    async fn poll_once<F: Future + Unpin>(future: F) -> Option<F::Output> {
        tokio::select! {
            biased;
            output = future => Some(output),
            () = std::future::ready(()) => None,
        }
    }

    #[tokio::test]
    async fn unreadable_answers_are_errors() {
        for outcome in [Ok("{"), Err("{}")] {
            assert_eq!(run_with(Some(outcome)).await.unwrap_err().code, "failed");
        }
    }
}
