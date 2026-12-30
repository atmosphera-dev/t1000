// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_INTEGRATION_PROCESSES_H_
#define T1000_TESTS_INTEGRATION_PROCESSES_H_

#include <sys/types.h>

#include <cstddef>
#include <string>
#include <vector>

namespace t1000 {

struct Process {
  pid_t id = 0;
  pid_t parent = 0;
  std::string command;  // With its arguments; empty for a zombie.
};

// The text of a file, or as much of it as can be read: a process may end while
// its files in /proc are read.
std::string ReadFile(const std::string& path);

// Every process below |ancestor|, zombies included.
std::vector<Process> Descendants(pid_t ancestor);

// The IDs of the direct children of this process: one per guest session.
std::vector<pid_t> Children();

// Kills the page processes below |session|, which must have loaded a page.
// Returns how many there were.
size_t KillRenderers(pid_t session);

// Kills the process below |session| that draws, on the graphics card if there
// is one. Returns how many there were.
size_t KillDrawer(pid_t session);

// Kills the browser process below |session|. Returns how many there were.
size_t KillEngine(pid_t session);

// Stops the browser process below |session|, so that it answers nothing any
// more. Returns how many there were.
size_t StopEngine(pid_t session);

// File descriptors this process has open.
size_t OpenFileCount();

}  // namespace t1000

#endif  // T1000_TESTS_INTEGRATION_PROCESSES_H_
