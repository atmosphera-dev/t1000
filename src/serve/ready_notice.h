// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SERVE_READY_NOTICE_H_
#define T1000_SERVE_READY_NOTICE_H_

namespace t1000 {

// Tells systemd that T1000 is ready, so that whoever starts it as a service
// gets control back only then. |address| is $NOTIFY_SOCKET, null if nobody
// waits. Returns whether systemd was told.
bool TellReady(const char* address);

}  // namespace t1000

#endif  // T1000_SERVE_READY_NOTICE_H_
