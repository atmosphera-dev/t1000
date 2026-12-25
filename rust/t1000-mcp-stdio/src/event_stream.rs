// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Reads server-sent events, as the HTML standard defines them.

use crate::failure::Failure;

const BYTE_ORDER_MARK: &[u8] = b"\xef\xbb\xbf";

/// Turns the bytes of one stream into the messages in it.
pub struct EventReader {
    /// The most bytes to keep for an event that is not complete yet.
    limit: usize,
    line: Vec<u8>,
    first_line_read: bool,
    after_carriage_return: bool,
    event: Event,
}

#[derive(Default)]
struct Event {
    kind: Vec<u8>,
    data: Vec<u8>,
}

impl EventReader {
    pub fn new(limit: usize) -> Self {
        Self {
            limit,
            line: Vec::new(),
            first_line_read: false,
            after_carriage_return: false,
            event: Event::default(),
        }
    }

    /// Takes the next bytes and returns the messages they complete.
    pub fn read(&mut self, mut bytes: &[u8]) -> Result<Vec<Vec<u8>>, Failure> {
        let mut messages = Vec::new();
        while let Some(&first) = bytes.first() {
            if std::mem::take(&mut self.after_carriage_return) && first == b'\n' {
                bytes = &bytes[1..];
                continue;
            }
            let end = bytes.iter().position(|byte| matches!(byte, b'\n' | b'\r'));
            let rest_of_line = &bytes[..end.unwrap_or(bytes.len())];
            let limit = self.limit.saturating_sub(self.event.data.len());
            append_within(limit, &mut self.line, rest_of_line)?;
            let Some(end) = end else {
                break;
            };
            self.after_carriage_return = bytes[end] == b'\r';
            bytes = &bytes[end + 1..];
            messages.extend(self.end_line());
        }
        Ok(messages)
    }

    fn end_line(&mut self) -> Option<Vec<u8>> {
        let mut line = std::mem::take(&mut self.line);
        if !std::mem::replace(&mut self.first_line_read, true) && line.starts_with(BYTE_ORDER_MARK)
        {
            line.drain(..BYTE_ORDER_MARK.len());
        }
        if line.is_empty() {
            return self.end_event();
        }
        let (field, value) = split_field(&line);
        self.set_field(field, value);
        None
    }

    fn set_field(&mut self, field: &[u8], value: &[u8]) {
        match field {
            b"data" => {
                self.event.data.extend_from_slice(value);
                self.event.data.push(b'\n');
            }
            b"event" => self.event.kind = value.to_vec(),
            _ => {}
        }
    }

    fn end_event(&mut self) -> Option<Vec<u8>> {
        let mut event = std::mem::take(&mut self.event);
        event.data.pop();
        let is_message = event.kind.is_empty() || event.kind == b"message";
        (is_message && !event.data.is_empty()).then_some(event.data)
    }
}

fn split_field(line: &[u8]) -> (&[u8], &[u8]) {
    match line.iter().position(|&byte| byte == b':') {
        Some(colon) => {
            let value = &line[colon + 1..];
            (&line[..colon], value.strip_prefix(b" ").unwrap_or(value))
        }
        None => (line, b""),
    }
}

/// Adds `bytes` to `buffer` unless it would then be longer than `limit`.
pub fn append_within(limit: usize, buffer: &mut Vec<u8>, bytes: &[u8]) -> Result<(), Failure> {
    if buffer.len() + bytes.len() > limit {
        return Err(Failure::oversized_answer());
    }
    buffer.extend_from_slice(bytes);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read_all(bytes: &[u8]) -> Vec<String> {
        let messages = EventReader::new(99).read(bytes).unwrap();
        let texts = messages.into_iter().map(String::from_utf8);
        texts.map(Result::unwrap).collect()
    }

    #[test]
    fn every_kind_of_line_end_works() {
        for stream in [
            "data: a\n\ndata: b\n\n",
            "data: a\r\rdata: b\r\r",
            "data: a\r\n\r\ndata: b\r\n\r\n",
        ] {
            assert_eq!(read_all(stream.as_bytes()), ["a", "b"], "{stream:?}");
        }
    }

    #[test]
    fn stream_can_be_cut_anywhere() {
        let stream = "\u{feff}id: 1\r\ndata: {\"a\":\r\ndata: \"\u{e9}\"}\r\n\r\ndata: b\r\n\r\n";
        for cut in 0..=stream.len() {
            let mut reader = EventReader::new(99);
            let mut messages = reader.read(&stream.as_bytes()[..cut]).unwrap();
            messages.extend(reader.read(&stream.as_bytes()[cut..]).unwrap());
            assert_eq!(
                messages,
                ["{\"a\":\n\"\u{e9}\"}".as_bytes(), b"b"],
                "cut at {cut}"
            );
        }
    }

    #[test]
    fn comments_other_events_and_unfinished_events_are_no_messages() {
        let stream = ": ping\n\nid: 1\nretry: 5\ndata:\n\nevent: other\ndata: a\n\n\
                      event: message\ndata:b\n\ndata: c\n";
        assert_eq!(read_all(stream.as_bytes()), ["b"]);
    }

    #[test]
    fn unfinished_events_are_limited_but_not_the_whole_stream() {
        let mut reader = EventReader::new(10);
        for _ in 0..9 {
            assert_eq!(reader.read(b"data: 1234\n\n").unwrap(), [b"1234"]);
        }
        // One endless line, and one endless event of short lines.
        assert!(EventReader::new(10).read(&[b'x'; 11]).is_err());
        assert!(EventReader::new(10).read(&b"data\n".repeat(11)).is_err());
        assert!(EventReader::new(10).read(&b"data:1\n".repeat(9)).is_err());
    }

    #[test]
    fn bytes_are_added_up_to_the_limit() {
        let mut buffer = b"ab".to_vec();
        assert!(append_within(4, &mut buffer, b"cd").is_ok());
        assert!(append_within(4, &mut buffer, b"e").is_err());
        assert_eq!(buffer, b"abcd");
    }
}
