// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! A connection that a client keeps open for as long as it lives. MCP over HTTP has
//! nothing that says when a client is gone.

use std::{
    io,
    pin::Pin,
    task::{Context, Poll},
    time::Duration,
};

use axum::body::Body;
use tokio::{
    io::{AsyncRead, ReadBuf},
    time::{Interval, interval},
};
use tokio_util::{
    io::ReaderStream,
    sync::{CancellationToken, DropGuard, WaitForCancellationFutureOwned},
};

/// How often something is sent. Without that, a connection to a machine that is
/// switched off would stay open.
const BEAT: Duration = Duration::from_secs(20);

/// Line breaks, now and then, until T1000 stops or nobody reads them any more.
struct Presence {
    beat: Interval,
    stopping: Pin<Box<WaitForCancellationFutureOwned>>,
    _ended: DropGuard,
}

/// The body of the answer. `ended` is cancelled when its connection is gone.
pub fn body_until(stopping: CancellationToken, ended: CancellationToken) -> Body {
    Body::from_stream(ReaderStream::new(Presence {
        beat: interval(BEAT),
        stopping: Box::pin(stopping.cancelled_owned()),
        _ended: ended.drop_guard(),
    }))
}

impl AsyncRead for Presence {
    fn poll_read(
        mut self: Pin<&mut Self>,
        context: &mut Context<'_>,
        buffer: &mut ReadBuf<'_>,
    ) -> Poll<io::Result<()>> {
        if self.stopping.as_mut().poll(context).is_ready() {
            return Poll::Ready(Ok(()));
        }
        self.beat.poll_tick(context).map(|_| {
            buffer.put_slice(b"\n");
            Ok(())
        })
    }
}
