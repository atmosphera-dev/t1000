// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Offers T1000's commands to agents over MCP. There is no browser logic in here:
//! a tool may select a command, with its description and parameters.

mod access;
mod clients;
mod core;
mod presence;
mod result;
mod server;
mod settings;
mod tools;

use std::path::PathBuf;

use t1000_plugin::{Host, Plugin, Problem, export_plugin};

use crate::{
    access::{Access, new_token, read_token, runtime_directory},
    server::Server,
    settings::Settings,
};

struct Mcp {
    host: Host,
    settings: Settings,
    running: Option<Running>,
}

struct Running {
    server: Server,
    access: Access,
}

impl Plugin for Mcp {
    const ID: &str = "mcp";
    const VERSION: &str = env!("CARGO_PKG_VERSION");

    fn create(host: Host, config: &str) -> Result<Self, Problem> {
        Ok(Self {
            host,
            settings: Settings::parse(config)?,
            running: None,
        })
    }

    fn start(&mut self) -> Result<(), Problem> {
        let mut access = Access::claim(&runtime_directory(std::env::var_os("XDG_RUNTIME_DIR"))?)?;
        let token = match &self.settings.token_file {
            Some(file) => read_token(&PathBuf::from(file))?,
            None => new_token()?,
        };
        let server = Server::start(self.host, &self.settings, token.clone())?;
        access.publish(server.url(), &token)?;
        self.host.log_info(&format!(
            "agents can connect to {}, with the token in {}",
            server.url(),
            access.file().display()
        ));
        self.running = Some(Running { server, access });
        Ok(())
    }

    fn stop(self) {
        if let Some(running) = self.running {
            running.server.stop();
            // Only now may another T1000 take the place.
            drop(running.access);
        }
    }
}

export_plugin!(Mcp);
