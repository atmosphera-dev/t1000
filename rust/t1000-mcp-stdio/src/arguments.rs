// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The command line.

use std::{ffi::OsString, path::PathBuf};

use reqwest::Url;

use crate::service::{ServiceSource, service_url};

pub const USAGE: &str = "\
Connects an MCP client that speaks stdio to the running T1000 service.

Usage: t1000-mcp-stdio [--url URL --token-file FILE]

Without options it finds the T1000 that `t1000 serve` runs for the same user.

Options:
  --url URL          Use the service at this address
  --token-file FILE  Read the access token from this file. Only you may have
                     access to it
  --help             Print this text
  --version          Print the version";

#[derive(Debug, PartialEq)]
pub enum Action {
    Relay(ServiceSource),
    PrintUsage,
    PrintVersion,
}

pub fn parse_arguments(
    arguments: impl IntoIterator<Item = OsString>,
    default_source: impl FnOnce() -> ServiceSource,
) -> Result<Action, String> {
    let mut arguments = arguments.into_iter();
    let mut url: Option<Url> = None;
    let mut token_file: Option<PathBuf> = None;
    while let Some(argument) = arguments.next() {
        let mut value = || {
            let name = argument.to_string_lossy();
            arguments.next().ok_or(format!("{name} needs a value"))
        };
        match argument.to_str() {
            Some("--url") => {
                let value = value()?;
                let value = value.to_str().ok_or("--url is not valid UTF-8")?;
                url = Some(service_url(value).ok_or("--url needs an http or https address")?);
            }
            Some("--token-file") => token_file = Some(value()?.into()),
            Some("--help") => return Ok(Action::PrintUsage),
            Some("--version") => return Ok(Action::PrintVersion),
            _ => return Err(format!("Unknown argument {}", argument.to_string_lossy())),
        }
    }
    match (url, token_file) {
        (Some(url), Some(token_file)) => {
            Ok(Action::Relay(ServiceSource::Given { url, token_file }))
        }
        (None, None) => Ok(Action::Relay(default_source())),
        _ => Err("--url and --token-file go together".to_owned()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn default_source() -> ServiceSource {
        ServiceSource::Published("/run/mcp.json".into())
    }

    fn parse(arguments: &[&str]) -> Result<Action, String> {
        parse_arguments(arguments.iter().map(OsString::from), default_source)
    }

    #[test]
    fn service_is_the_published_one_unless_given() {
        assert_eq!(parse(&[]), Ok(Action::Relay(default_source())));
        assert_eq!(
            parse(&["--url", "https://host/mcp", "--token-file", "/t"]),
            Ok(Action::Relay(ServiceSource::Given {
                url: Url::parse("https://host/mcp").unwrap(),
                token_file: "/t".into(),
            }))
        );
    }

    #[test]
    fn information_is_printed_on_request() {
        assert_eq!(parse(&["--help"]), Ok(Action::PrintUsage));
        assert_eq!(parse(&["--version"]), Ok(Action::PrintVersion));
    }

    #[test]
    fn incomplete_or_wrong_arguments_are_errors() {
        for arguments in [
            &["--url", "http://host/mcp"][..],
            &["--token-file", "/t"],
            &["--token-file"],
            &["--url", "ftp://host/", "--token-file", "/t"],
            &["--url", "host", "--token-file", "/t"],
            &["--other"],
        ] {
            assert!(parse(arguments).is_err(), "{arguments:?}");
        }
    }
}
