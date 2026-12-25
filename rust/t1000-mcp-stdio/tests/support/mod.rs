// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later

pub mod client;
pub mod service;

use std::time::Duration;

/// How long to wait for something that is bound to happen.
pub const PATIENCE: Duration = Duration::from_secs(60);
