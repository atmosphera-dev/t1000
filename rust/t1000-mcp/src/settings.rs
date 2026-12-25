// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The `mcp` part of T1000's configuration.

use serde::Deserialize;

/// T1000 has checked the names and types before, and made paths absolute.
#[derive(Debug, Deserialize, PartialEq)]
#[serde(default, deny_unknown_fields)]
pub struct Settings {
    /// The address to listen on, or a name for it.
    pub listen: String,
    /// 0 for any free one.
    pub port: u16,
    pub token_file: Option<String>,
    /// More names that requests may use for this machine.
    pub hosts: Vec<String>,
    /// The web pages that may connect, like `https://example.com:443`.
    pub origins: Vec<String>,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            listen: "127.0.0.1".to_owned(),
            port: 0,
            token_file: None,
            hosts: Vec::new(),
            origins: Vec::new(),
        }
    }
}

impl Settings {
    pub fn parse(config: &str) -> Result<Self, String> {
        serde_json::from_str(config).map_err(|error| format!("the settings are wrong: {error}"))
    }

    /// The names a request may have in its `Host` header. A web page that got a
    /// name of its own to point here would show up with that name.
    pub fn allowed_hosts(&self) -> Vec<String> {
        let mut hosts = ["localhost", "127.0.0.1", "::1"].map(String::from).to_vec();
        hosts.push(self.listen.clone());
        hosts.extend(self.hosts.iter().cloned());
        hosts
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn everything_is_optional() {
        let settings = Settings::parse("{}").unwrap();
        assert_eq!(settings, Settings::default());
        assert_eq!((settings.listen.as_str(), settings.port), ("127.0.0.1", 0));
    }

    #[test]
    fn reads_every_key() {
        let settings = Settings::parse(
            r#"{"listen": "box.lan", "port": 4000, "token_file": "/t",
                "hosts": ["a"], "origins": ["https://b:443"]}"#,
        )
        .unwrap();
        assert_eq!(settings.port, 4000);
        assert_eq!(settings.token_file.as_deref(), Some("/t"));
        assert_eq!(settings.origins, ["https://b:443"]);
        assert_eq!(
            settings.allowed_hosts(),
            ["localhost", "127.0.0.1", "::1", "box.lan", "a"]
        );
    }

    #[test]
    fn names_what_is_wrong() {
        let problem = Settings::parse(r#"{"prot": 1}"#).unwrap_err();
        assert!(problem.contains("`prot`"), "{problem}");
    }
}
