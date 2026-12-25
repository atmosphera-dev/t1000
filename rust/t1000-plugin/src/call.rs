// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
use crate::caller::Caller;
use crate::host::{Host, HostError, Outcome};
use crate::text::error_json;

/// A call to one of the plugin's commands that waits for its answer. If it is
/// dropped without one, the caller gets the error `failed`.
pub struct Call {
    host: Host,
    number: u64,
    caller: Caller,
    answered: bool,
}

impl Call {
    pub(crate) fn new(host: Host, number: u64, caller: Caller) -> Self {
        Self {
            host,
            number,
            caller,
            answered: false,
        }
    }

    /// The number of the call, as in the events `call.started` and
    /// `call.finished`.
    pub fn number(&self) -> u64 {
        self.number
    }

    /// For whom the command is called.
    pub fn caller(&self) -> &Caller {
        &self.caller
    }

    /// Answers with a result, a JSON object, or an error, for example from
    /// [`error_json`]. If T1000 refuses the text as [`HostError::Invalid`], the
    /// caller gets the error `failed` instead.
    pub fn reply(mut self, outcome: Outcome<'_>) -> Result<(), HostError> {
        let status = self.host.reply(self.number, outcome);
        self.answered = status != Err(HostError::Invalid);
        status
    }
}

impl Drop for Call {
    fn drop(&mut self) {
        if !self.answered {
            let error = error_json(
                "failed",
                "The plugin did not answer this command. See the log of T1000.",
            );
            // Nobody waits for the answer any more if this does not work.
            let _ = self.host.reply(self.number, Err(&error));
        }
    }
}
