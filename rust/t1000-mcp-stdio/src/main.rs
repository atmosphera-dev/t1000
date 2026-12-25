// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Relays MCP between a client on stdin and stdout and the T1000 service.

mod arguments;
mod connection;
mod event_stream;
mod failure;
mod headers;
mod lines;
mod message;
mod relay;
mod service;
mod session;

use std::{io, os::fd::AsFd, process::ExitCode, thread};

use arguments::{Action, USAGE, parse_arguments};
use connection::Connection;
use lines::wait_until_unread;
use service::{ServiceSource, current_user, published_file};
use tokio::sync::oneshot;

const WRONG_ARGUMENTS: u8 = 2;

fn main() -> ExitCode {
    let action = parse_arguments(std::env::args_os().skip(1), || {
        let directory = std::env::var_os("XDG_RUNTIME_DIR");
        ServiceSource::Published(published_file(directory, current_user()))
    });
    match action {
        Ok(Action::Relay(source)) => match relay_stdio(source) {
            Ok(()) => ExitCode::SUCCESS,
            Err(error) => {
                eprintln!("t1000-mcp-stdio: {error}");
                ExitCode::FAILURE
            }
        },
        Ok(Action::PrintUsage) => {
            println!("{USAGE}");
            ExitCode::SUCCESS
        }
        Ok(Action::PrintVersion) => {
            println!("t1000-mcp-stdio {}", env!("CARGO_PKG_VERSION"));
            ExitCode::SUCCESS
        }
        Err(problem) => {
            eprintln!("t1000-mcp-stdio: {problem}\n\n{USAGE}");
            ExitCode::from(WRONG_ARGUMENTS)
        }
    }
}

fn relay_stdio(source: ServiceSource) -> Result<(), Box<dyn std::error::Error>> {
    let connection = Connection::new(source)?;
    let runtime = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()?;
    let result = runtime.block_on(relay::run(
        connection,
        tokio::io::stdin(),
        tokio::io::stdout(),
        client_left(),
    ));
    // A pending read of stdin cannot be stopped and must not hold up the end.
    runtime.shutdown_background();
    Ok(result?)
}

/// Ends when the client has closed its end of stdout.
async fn client_left() {
    let (sender, left) = oneshot::channel();
    // Not one of tokio's threads: it usually waits as long as the program runs.
    thread::spawn(move || match wait_until_unread(io::stdout().as_fd()) {
        Ok(()) => drop(sender.send(())),
        Err(error) => eprintln!("t1000-mcp-stdio: cannot watch stdout: {error}"),
    });
    if left.await.is_err() {
        std::future::pending::<()>().await;
    }
}
