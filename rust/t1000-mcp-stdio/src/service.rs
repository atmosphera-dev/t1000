// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Finds the running service: its address and the token it asks for.

use std::{
    ffi::OsString,
    fs::File,
    io::{self, Read},
    os::unix::fs::MetadataExt,
    path::{Path, PathBuf},
};

use reqwest::{Url, header::HeaderValue};
use serde_json::Value;

use crate::failure::Failure;

/// Where the address and the token come from.
#[derive(Clone, Debug, PartialEq)]
pub enum ServiceSource {
    /// The file a running T1000 writes for programs of the same user.
    Published(PathBuf),
    /// The command line.
    Given { url: Url, token_file: PathBuf },
}

pub struct Service {
    pub url: Url,
    /// The value of the `Authorization` header.
    pub authorization: HeaderValue,
}

impl ServiceSource {
    /// Reads the files anew for each message, so a restarted service is found.
    pub fn find(&self) -> Result<Service, Failure> {
        match self {
            Self::Published(path) => {
                let content = read_private_file(path).map_err(|error| match error.kind() {
                    io::ErrorKind::NotFound => self.not_running(),
                    _ => unusable_file(path, &error.to_string()),
                })?;
                parse_published(&content).map_err(|problem| unusable_file(path, problem))
            }
            Self::Given { url, token_file } => {
                let token = read_private_file(token_file)
                    .map_err(|error| unusable_file(token_file, &error.to_string()))?;
                let authorization = bearer(token.trim())
                    .ok_or_else(|| unusable_file(token_file, "it does not hold a token"))?;
                Ok(Service {
                    url: url.clone(),
                    authorization,
                })
            }
        }
    }

    pub fn not_running(&self) -> Failure {
        Failure::not_delivered(match self {
            Self::Published(_) => "T1000 is not running. Start it with `t1000 serve`.".to_owned(),
            Self::Given { url, .. } => format!(
                "T1000 does not answer at {}. Start it there with `t1000 serve`, or correct --url.",
                url.origin().ascii_serialization()
            ),
        })
    }
}

/// The file's place, `$XDG_RUNTIME_DIR/t1000/mcp.json`. Many MCP clients start
/// their servers without that variable; then this is the directory systemd
/// gives every user.
pub fn published_file(runtime_directory: Option<OsString>, user: u32) -> PathBuf {
    runtime_directory
        .map(PathBuf::from)
        .filter(|directory| directory.is_absolute())
        .unwrap_or_else(|| format!("/run/user/{user}").into())
        .join("t1000/mcp.json")
}

pub fn current_user() -> u32 {
    // SAFETY: geteuid has no preconditions and cannot fail.
    unsafe { libc::geteuid() }
}

pub fn service_url(text: &str) -> Option<Url> {
    let url = Url::parse(text).ok()?;
    matches!(url.scheme(), "http" | "https").then_some(url)
}

fn unusable_file(path: &Path, problem: &str) -> Failure {
    Failure::not_delivered(format!("Cannot use {}: {problem}", path.display()))
}

/// Errors must not quote the content: it holds the token.
fn parse_published(content: &str) -> Result<Service, &'static str> {
    let content: Value = serde_json::from_str(content).map_err(|_| "it is not valid JSON")?;
    let text = |key: &str| content.get(key).and_then(Value::as_str);
    let url = text("url")
        .and_then(service_url)
        .ok_or("it has no valid \"url\"")?;
    let authorization = text("token")
        .and_then(bearer)
        .ok_or("it has no valid \"token\"")?;
    Ok(Service { url, authorization })
}

fn bearer(token: &str) -> Option<HeaderValue> {
    if token.is_empty() {
        return None;
    }
    let mut value = HeaderValue::from_str(&format!("Bearer {token}")).ok()?;
    value.set_sensitive(true);
    Some(value)
}

/// Checks the opened file, so it cannot be exchanged after the check.
fn read_private_file(path: &Path) -> io::Result<String> {
    let mut file = File::open(path)?;
    let metadata = file.metadata()?;
    if let Some(problem) = privacy_problem(metadata.uid(), metadata.mode(), current_user()) {
        return Err(io::Error::new(io::ErrorKind::PermissionDenied, problem));
    }
    let mut content = String::new();
    file.read_to_string(&mut content)?;
    Ok(content)
}

fn privacy_problem(owner: u32, mode: u32, user: u32) -> Option<&'static str> {
    if owner != user {
        Some("it belongs to another user")
    } else if mode & 0o077 != 0 {
        Some("other users have access to it. Allow only yourself, with mode 0600")
    } else {
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, os::unix::fs::PermissionsExt};

    #[test]
    fn published_file_is_in_the_runtime_directory() {
        let place = |directory: Option<&str>| published_file(directory.map(Into::into), 1000);
        assert_eq!(place(Some("/r")), Path::new("/r/t1000/mcp.json"));
        let usual = Path::new("/run/user/1000/t1000/mcp.json");
        assert_eq!(place(None), usual);
        assert_eq!(place(Some("")), usual);
        assert_eq!(place(Some("relative")), usual);
    }

    #[test]
    fn only_a_file_private_to_the_user_is_accepted() {
        assert_eq!(privacy_problem(1000, 0o100600, 1000), None);
        assert_eq!(privacy_problem(1000, 0o100400, 1000), None);
        assert!(privacy_problem(0, 0o100600, 1000).is_some());
        for mode in [0o100640, 0o100604, 0o100620, 0o100602] {
            assert!(privacy_problem(1000, mode, 1000).is_some(), "{mode:o}");
        }
    }

    fn write_private(content: &str) -> tempfile::NamedTempFile {
        let file = tempfile::NamedTempFile::new().unwrap();
        fs::write(file.path(), content).unwrap();
        file
    }

    #[test]
    fn published_file_gives_the_address_and_the_token() {
        let file = write_private(r#"{"url": "http://127.0.0.1:5/mcp", "token": "secret"}"#);
        let source = ServiceSource::Published(file.path().into());
        let service = source.find().ok().unwrap();
        assert_eq!(service.url.as_str(), "http://127.0.0.1:5/mcp");
        assert_eq!(service.authorization, "Bearer secret");
        assert!(!format!("{:?}", service.authorization).contains("secret"));
    }

    #[test]
    fn given_token_may_end_with_a_line_break() {
        let file = write_private("secret\n");
        let source = ServiceSource::Given {
            url: Url::parse("https://host/mcp").unwrap(),
            token_file: file.path().into(),
        };
        assert_eq!(source.find().ok().unwrap().authorization, "Bearer secret");
    }

    #[test]
    fn unusable_files_are_explained_without_the_token() {
        for content in [
            r#"{"url": "http://h/mcp", "token": "secret""#,
            r#"{"url": "secret", "token": "secret"}"#,
            r#"{"url": "http://h/mcp", "token": ["secret"]}"#,
            r#"{"url": "http://h/mcp", "token": "secret\n"}"#,
            r#"{"url": "http://h/mcp", "token": ""}"#,
        ] {
            let file = write_private(content);
            let source = ServiceSource::Published(file.path().into());
            let message = source.find().err().unwrap().message;
            assert!(message.starts_with("Cannot use "), "{message}");
            assert!(!message.contains("secret"), "{message}");
        }
    }

    #[test]
    fn missing_and_shared_files_are_told_apart() {
        let file = write_private(r#"{"url": "http://h/mcp", "token": "secret"}"#);
        let source = ServiceSource::Published(file.path().into());
        fs::set_permissions(file.path(), fs::Permissions::from_mode(0o644)).unwrap();
        let message = source.find().err().unwrap().message;
        assert!(message.contains("other users have access"), "{message}");
        fs::remove_file(file.path()).unwrap();
        let message = source.find().err().unwrap().message;
        assert_eq!(
            message,
            "T1000 is not running. Start it with `t1000 serve`."
        );
    }
}
