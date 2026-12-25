// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The two ends of stdio: whole lines in, whole lines out.

use std::{
    io,
    os::fd::{AsRawFd, BorrowedFd},
};

use tokio::{
    io::{AsyncBufReadExt, AsyncRead, AsyncWrite, AsyncWriteExt, BufReader},
    sync::mpsc,
};

/// Passes on each line that is not blank, also a last one without an end.
pub async fn read_lines(input: impl AsyncRead + Unpin, lines: mpsc::Sender<Vec<u8>>) {
    let mut input = BufReader::new(input);
    loop {
        let mut line = Vec::new();
        match input.read_until(b'\n', &mut line).await {
            Ok(0) => return,
            Ok(_) if line.trim_ascii().is_empty() => {}
            Ok(_) => {
                if lines.send(line.trim_ascii().to_vec()).await.is_err() {
                    return;
                }
            }
            Err(error) => {
                eprintln!("t1000-mcp-stdio: cannot read stdin: {error}");
                return;
            }
        }
    }
}

/// The only writer of the output, so lines never mix.
pub async fn write_lines(
    mut lines: mpsc::Receiver<String>,
    mut output: impl AsyncWrite + Unpin,
) -> io::Result<()> {
    while let Some(mut line) = lines.recv().await {
        line.push('\n');
        output.write_all(line.as_bytes()).await?;
        output.flush().await?;
    }
    Ok(())
}

/// Blocks until nobody can read `output` any more. A failed write shows that
/// too, but only if there is something to write.
pub fn wait_until_unread(output: BorrowedFd) -> io::Result<()> {
    let mut poll = libc::pollfd {
        fd: output.as_raw_fd(),
        events: 0, // The end of the readers is always reported.
        revents: 0,
    };
    loop {
        // SAFETY: `poll` is one valid pollfd, and `output` stays open meanwhile.
        if unsafe { libc::poll(&mut poll, 1, -1) } >= 0 {
            return Ok(());
        }
        let error = io::Error::last_os_error();
        if error.kind() != io::ErrorKind::Interrupted {
            return Err(error);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        os::{fd::AsFd, unix::net::UnixStream},
        sync::mpsc::{RecvTimeoutError, channel},
        thread,
        time::Duration,
    };

    /// Clients use pipes or, like Node.js, socket pairs.
    fn reports_when_the_last_reader_leaves<R: AsFd>(reader: R, output: impl AsFd + Send + 'static) {
        let copy = reader.as_fd().try_clone_to_owned().unwrap();
        let (sender, unread) = channel();
        thread::spawn(move || sender.send(wait_until_unread(output.as_fd()).is_ok()));
        drop(reader);
        let early = unread.recv_timeout(Duration::from_millis(50));
        assert_eq!(early, Err(RecvTimeoutError::Timeout));
        drop(copy);
        assert_eq!(unread.recv_timeout(Duration::from_secs(60)), Ok(true));
    }

    #[test]
    fn end_of_the_readers_is_noticed_without_writing() {
        let (reader, writer) = io::pipe().unwrap();
        reports_when_the_last_reader_leaves(reader, writer);
        let (reader, writer) = UnixStream::pair().unwrap();
        reports_when_the_last_reader_leaves(reader, writer);
    }

    #[tokio::test]
    async fn lines_are_passed_on_without_blank_ones() {
        let (sender, mut receiver) = mpsc::channel(9);
        read_lines(&b"a\r\n\n  \nb c\nlast"[..], sender).await;
        let mut lines = Vec::new();
        while let Some(line) = receiver.recv().await {
            lines.push(String::from_utf8(line).unwrap());
        }
        assert_eq!(lines, ["a", "b c", "last"]);
    }

    #[tokio::test]
    async fn every_line_is_ended() {
        let (sender, receiver) = mpsc::channel(9);
        sender.send("a".into()).await.unwrap();
        sender.send("b".into()).await.unwrap();
        drop(sender);
        let mut output = Vec::new();
        write_lines(receiver, &mut output).await.unwrap();
        assert_eq!(output, b"a\nb\n");
    }
}
