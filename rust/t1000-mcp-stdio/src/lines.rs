// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The two ends of stdio: whole lines in, whole lines out.

use std::io;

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

#[cfg(test)]
mod tests {
    use super::*;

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
