// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! Reads server-sent events, as the HTML standard defines them.

use std::time::Duration;

const BYTE_ORDER_MARK: &[u8] = b"\xef\xbb\xbf";

/// Where to continue when a stream has to be opened again.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Position {
    pub last_event_id: Option<String>,
    /// How long the service asks to wait before that.
    pub retry: Option<Duration>,
}

/// Turns the bytes of one stream into the messages in it.
#[derive(Default)]
pub struct EventReader {
    pub position: Position,
    /// Events seen, including those that only carry an ID.
    pub events: usize,
    line: Vec<u8>,
    first_line_read: bool,
    after_carriage_return: bool,
    event: Event,
}

#[derive(Default)]
struct Event {
    id: Option<String>,
    kind: Vec<u8>,
    data: Vec<u8>,
    has_fields: bool,
}

impl EventReader {
    pub fn continuing(position: Position) -> Self {
        Self {
            position,
            ..Self::default()
        }
    }

    /// Takes the next bytes and returns the messages they complete.
    pub fn read(&mut self, mut bytes: &[u8]) -> Vec<Vec<u8>> {
        let mut messages = Vec::new();
        while let Some(&first) = bytes.first() {
            if std::mem::take(&mut self.after_carriage_return) && first == b'\n' {
                bytes = &bytes[1..];
                continue;
            }
            let Some(end) = bytes.iter().position(|byte| matches!(byte, b'\n' | b'\r')) else {
                self.line.extend_from_slice(bytes);
                break;
            };
            self.line.extend_from_slice(&bytes[..end]);
            self.after_carriage_return = bytes[end] == b'\r';
            bytes = &bytes[end + 1..];
            messages.extend(self.end_line());
        }
        messages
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
            b"id" if !value.contains(&0) => {
                self.event.id = String::from_utf8(value.to_vec()).ok();
            }
            b"retry" => match parse_milliseconds(value) {
                Some(retry) => self.position.retry = Some(retry),
                None => return,
            },
            _ => return,
        }
        self.event.has_fields = true;
    }

    fn end_event(&mut self) -> Option<Vec<u8>> {
        let mut event = std::mem::take(&mut self.event);
        if !event.has_fields {
            return None;
        }
        self.events += 1;
        if let Some(id) = event.id {
            self.position.last_event_id = Some(id).filter(|id| !id.is_empty());
        }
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

fn parse_milliseconds(value: &[u8]) -> Option<Duration> {
    if !value.iter().all(u8::is_ascii_digit) {
        return None;
    }
    let milliseconds = std::str::from_utf8(value).ok()?.parse().ok()?;
    Some(Duration::from_millis(milliseconds))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read_all(bytes: &[u8]) -> (Vec<String>, EventReader) {
        let mut reader = EventReader::default();
        let messages = reader.read(bytes);
        let texts = messages
            .into_iter()
            .map(|message| String::from_utf8(message).unwrap())
            .collect();
        (texts, reader)
    }

    #[test]
    fn every_kind_of_line_end_works() {
        for stream in [
            "data: a\n\ndata: b\n\n",
            "data: a\r\rdata: b\r\r",
            "data: a\r\n\r\ndata: b\r\n\r\n",
        ] {
            assert_eq!(read_all(stream.as_bytes()).0, ["a", "b"], "{stream:?}");
        }
    }

    #[test]
    fn stream_can_be_cut_anywhere() {
        let stream = "\u{feff}id: 1\r\ndata: {\"a\":\r\ndata: \"\u{e9}\"}\r\n\r\ndata: b\r\n\r\n";
        for cut in 0..=stream.len() {
            let mut reader = EventReader::default();
            let mut messages = reader.read(&stream.as_bytes()[..cut]);
            messages.extend(reader.read(&stream.as_bytes()[cut..]));
            assert_eq!(
                messages,
                ["{\"a\":\n\"\u{e9}\"}".as_bytes(), b"b"],
                "cut at {cut}"
            );
            assert_eq!(reader.position.last_event_id.as_deref(), Some("1"));
        }
    }

    #[test]
    fn comments_other_events_and_unfinished_events_are_no_messages() {
        let (messages, reader) =
            read_all(b": ping\n\nevent: other\ndata: a\n\nevent: message\ndata:b\n\ndata: c\n");
        assert_eq!(messages, ["b"]);
        assert_eq!(reader.events, 2);
    }

    #[test]
    fn event_without_data_still_sets_the_position() {
        let (messages, reader) = read_all(b"id: 5/0\nretry: 3000\ndata:\n\n");
        assert!(messages.is_empty());
        assert_eq!(reader.events, 1);
        assert_eq!(
            reader.position,
            Position {
                last_event_id: Some("5/0".into()),
                retry: Some(Duration::from_secs(3)),
            }
        );
    }

    #[test]
    fn position_counts_only_finished_events_and_survives_a_new_stream() {
        let (_, reader) = read_all(b"id: 1\ndata: a\n\nid: 2\ndata: b\n");
        assert_eq!(reader.position.last_event_id.as_deref(), Some("1"));
        let mut next = EventReader::continuing(reader.position);
        next.read(b"data: c\n\n");
        assert_eq!(next.position.last_event_id.as_deref(), Some("1"));
        next.read(b"id\ndata: d\n\n");
        assert_eq!(next.position.last_event_id, None);
    }

    #[test]
    fn invalid_retry_is_ignored() {
        let (_, reader) = read_all(b"retry: 1s\n\nretry: -1\n\nretry:\n\n");
        assert_eq!(reader.position.retry, None);
    }
}
