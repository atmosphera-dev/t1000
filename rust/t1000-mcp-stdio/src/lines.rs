// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The two ends of stdio: whole lines in, whole lines out.

use std::{
    io,
    os::fd::{AsRawFd, BorrowedFd},
};

use tokio::{
    io::{
        AsyncBufRead, AsyncBufReadExt, AsyncRead, AsyncReadExt, AsyncWrite, AsyncWriteExt,
        BufReader,
    },
    sync::mpsc,
};

use crate::failure::Failure;

/// Passes on each line that is not blank, also a last one without an end. A
/// line of more than `limit` bytes is replaced by the error to answer with.
pub async fn read_lines(
    input: impl AsyncRead + Unpin,
    limit: usize,
    lines: mpsc::Sender<Result<Vec<u8>, Failure>>,
) {
    let mut input = BufReader::new(input);
    loop {
        let line = match read_line(&mut input, limit).await {
            Ok(Some(line)) => line,
            Ok(None) => return,
            Err(error) => {
                eprintln!("t1000-mcp-stdio: cannot read stdin: {error}");
                return;
            }
        };
        let is_blank = matches!(&line, Ok(line) if line.trim_ascii().is_empty());
        if !is_blank && lines.send(line).await.is_err() {
            return;
        }
    }
}

/// Reads one line with its end, or nothing at the end of the input.
async fn read_line(
    input: &mut (impl AsyncBufRead + Unpin),
    limit: usize,
) -> io::Result<Option<Result<Vec<u8>, Failure>>> {
    let mut line = Vec::new();
    let mut is_too_long = false;
    loop {
        // With one more byte, a last line that just fits differs from the start
        // of a longer one.
        let mut limited = input.take(limit as u64 + 1);
        let read = limited.read_until(b'\n', &mut line).await?;
        let is_over = read == 0 || line.ends_with(b"\n");
        if line.len() > limit {
            is_too_long = true;
            line.clear();
        }
        if is_over {
            break;
        }
    }
    Ok(if is_too_long {
        let failure = "A message of more than 64 MB is not relayed";
        Some(Err(Failure::invalid_request(failure)))
    } else {
        (!line.is_empty()).then_some(Ok(line))
    })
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

    async fn read_all(input: &'static [u8]) -> Vec<Result<Vec<u8>, Failure>> {
        let (sender, mut receiver) = mpsc::channel(9);
        read_lines(input, 6, sender).await;
        let mut lines = Vec::new();
        while let Some(line) = receiver.recv().await {
            lines.push(line);
        }
        lines
    }

    #[tokio::test]
    async fn lines_are_passed_on_without_blank_ones() {
        let lines = read_all(b"a\r\n\n  \nb c\nlast").await;
        let expected = [&b"a\r\n"[..], b"b c\n", b"last"];
        assert_eq!(lines, expected.map(|line| Ok(line.to_vec())));
    }

    #[tokio::test]
    async fn line_that_is_too_long_is_one_error() {
        let lines = read_all(b"12345\n1234567890123456789\nb\n1234567").await;
        assert_eq!(lines.len(), 4);
        assert_eq!(lines[0], Ok(b"12345\n".to_vec()));
        assert!(lines[1].is_err());
        assert_eq!(lines[2], Ok(b"b\n".to_vec()));
        assert!(lines[3].is_err());
    }

    #[tokio::test]
    async fn last_line_may_be_as_long_as_the_limit() {
        for line in [&b"123456"[..], b"12345\n"] {
            assert_eq!(read_all(line).await, [Ok(line.to_vec())]);
        }
        for line in [&b"1234567"[..], b"123456\n", b"1234567890123"] {
            let lines = read_all(line).await;
            assert_eq!(lines.len(), 1);
            assert!(lines[0].is_err());
        }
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
