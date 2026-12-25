// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! How programs of the same user find T1000 and prove that they may use it:
//! `mcp.json` with the address and the token.

use std::{
    ffi::OsString,
    fs::{self, DirBuilder, File, OpenOptions, TryLockError},
    io::{self, Read, Write},
    os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
};

use serde_json::json;

/// The place of one T1000 among the programs of its user. Dropping it removes the
/// file.
#[derive(Debug)]
pub struct Access {
    file: PathBuf,
    /// Locked as long as this T1000 runs, however it ends. The file stays, because
    /// a new one could be locked while the old one still is.
    _lock: File,
}

impl Access {
    /// Fails if another T1000 has it.
    pub fn claim(runtime_directory: &Path) -> Result<Self, String> {
        let directory = runtime_directory.join("t1000");
        let lock = create_private_directory(&directory)
            .and_then(|()| {
                open_private(&directory.join("mcp.lock"), OpenOptions::new().create(true))
            })
            .map_err(|error| {
                format!(
                    "cannot use {}: {error}. Set XDG_RUNTIME_DIR to a directory of your own",
                    directory.display()
                )
            })?;
        match lock.try_lock() {
            Ok(()) => Ok(Self {
                file: directory.join("mcp.json"),
                _lock: lock,
            }),
            Err(TryLockError::WouldBlock) => Err(
                "another T1000 of this user already offers MCP. Stop it, or start this one \
                 with \"mcp\": {\"enabled\": false} in its configuration"
                    .to_owned(),
            ),
            Err(TryLockError::Error(error)) => {
                Err(format!("cannot lock {}: {error}", directory.display()))
            }
        }
    }

    pub fn file(&self) -> &Path {
        &self.file
    }

    /// Writes the file in one step. One that a killed T1000 left is replaced.
    pub fn publish(&mut self, url: &str, token: &str) -> Result<(), String> {
        let unfinished = self.file.with_extension("json.new");
        let content = json!({"url": url, "token": token}).to_string();
        remove_if_there(&unfinished)
            .and_then(|()| open_private(&unfinished, OpenOptions::new().create_new(true)))
            .and_then(|mut file| file.write_all(content.as_bytes()))
            .and_then(|()| fs::rename(&unfinished, &self.file))
            .map_err(|error| format!("cannot write {}: {error}", self.file.display()))
    }
}

impl Drop for Access {
    fn drop(&mut self) {
        // If this fails, the file names a service that does not answer, which is
        // what programs expect of a T1000 that was killed.
        let _ = remove_if_there(&self.file);
    }
}

fn create_private_directory(directory: &Path) -> io::Result<()> {
    match DirBuilder::new().mode(0o700).create(directory) {
        Err(error) if error.kind() != io::ErrorKind::AlreadyExists => Err(error),
        _ => Ok(()),
    }
}

fn open_private(path: &Path, options: &mut OpenOptions) -> io::Result<File> {
    options.write(true).mode(0o600).open(path)
}

fn remove_if_there(path: &Path) -> io::Result<()> {
    match fs::remove_file(path) {
        Err(error) if error.kind() != io::ErrorKind::NotFound => Err(error),
        _ => Ok(()),
    }
}

/// `$XDG_RUNTIME_DIR`, or the directory systemd gives every user. The stdio
/// wrapper looks in the same places.
pub fn runtime_directory(variable: Option<OsString>) -> Result<PathBuf, String> {
    if let Some(directory) = variable
        .map(PathBuf::from)
        .filter(|path| path.is_absolute())
    {
        return Ok(directory);
    }
    let user = fs::metadata("/proc/self")
        .map_err(|error| format!("cannot find out the user: {error}. Set XDG_RUNTIME_DIR"))?
        .uid();
    Ok(format!("/run/user/{user}").into())
}

/// 256 random bits.
pub fn new_token() -> Result<String, String> {
    let mut bytes = [0; 32];
    File::open("/dev/urandom")
        .and_then(|mut source| source.read_exact(&mut bytes))
        .map_err(|error| format!("cannot read /dev/urandom: {error}"))?;
    Ok(bytes.iter().map(|byte| format!("{byte:02x}")).collect())
}

/// A token somebody chose. The errors do not quote it.
pub fn read_token(file: &Path) -> Result<String, String> {
    let content = fs::read_to_string(file)
        .map_err(|error| format!("cannot read mcp.token_file {}: {error}", file.display()))?;
    let token = content.trim();
    if token.is_empty() || !token.bytes().all(|byte| byte.is_ascii_graphic()) {
        return Err(format!(
            "mcp.token_file {} must hold one line of printable ASCII without spaces",
            file.display()
        ));
    }
    Ok(token.to_owned())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::PermissionsExt;

    fn mode(path: &Path) -> u32 {
        fs::metadata(path).unwrap().permissions().mode() & 0o777
    }

    #[test]
    fn file_is_private_and_goes_with_the_service() {
        let runtime = tempfile::tempdir().unwrap();
        let mut access = Access::claim(runtime.path()).unwrap();
        let file = runtime.path().join("t1000/mcp.json");
        assert!(!file.exists());
        fs::write(&file, "left by a killed one").unwrap();
        fs::write(runtime.path().join("t1000/mcp.json.new"), "unfinished").unwrap();
        access.publish("http://127.0.0.1:1/mcp", "abc").unwrap();
        assert_eq!(access.file(), file);
        assert_eq!(mode(&file), 0o600);
        assert_eq!(mode(&runtime.path().join("t1000")), 0o700);
        let content: serde_json::Value =
            serde_json::from_str(&fs::read_to_string(&file).unwrap()).unwrap();
        assert_eq!(
            content,
            json!({"url": "http://127.0.0.1:1/mcp", "token": "abc"})
        );
        drop(access);
        assert!(!file.exists());
    }

    #[test]
    fn only_one_service_at_a_time() {
        let runtime = tempfile::tempdir().unwrap();
        let mut first = Access::claim(runtime.path()).unwrap();
        first.publish("http://127.0.0.1:1/mcp", "abc").unwrap();
        let problem = Access::claim(runtime.path()).unwrap_err();
        assert!(problem.contains("another T1000"), "{problem}");
        assert!(first.file().exists(), "the second one removed the file");
        drop(first);
        Access::claim(runtime.path()).unwrap();
    }

    #[test]
    fn says_which_directory_does_not_work() {
        let problem = Access::claim(Path::new("/no/such")).unwrap_err();
        assert!(problem.contains("/no/such/t1000"), "{problem}");
        assert!(problem.contains("XDG_RUNTIME_DIR"), "{problem}");
    }

    #[test]
    fn runtime_directory_follows_the_variable() {
        let given = runtime_directory(Some("/run/me".into())).unwrap();
        assert_eq!(given, Path::new("/run/me"));
        for unusable in [None, Some("".into()), Some("relative".into())] {
            let standard = runtime_directory(unusable).unwrap();
            assert!(standard.starts_with("/run/user"), "{standard:?}");
        }
    }

    #[test]
    fn tokens_are_long_and_new() {
        let token = new_token().unwrap();
        assert_eq!(token.len(), 64);
        assert!(token.bytes().all(|byte| byte.is_ascii_hexdigit()));
        assert_ne!(token, new_token().unwrap());
    }

    #[test]
    fn chosen_token_must_fit_into_a_header() {
        let directory = tempfile::tempdir().unwrap();
        let file = directory.path().join("token");
        fs::write(&file, "s3cret!\n").unwrap();
        assert_eq!(read_token(&file).unwrap(), "s3cret!");
        for unusable in ["", "\n", "two words", "caf\u{e9}"] {
            fs::write(&file, unusable).unwrap();
            assert!(read_token(&file).unwrap_err().contains("printable"));
        }
        assert!(read_token(Path::new("/no/such")).is_err());
    }
}
