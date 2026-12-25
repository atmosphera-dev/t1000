// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "child.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <csignal>
#include <cstdlib>
#include <utility>

namespace t1000::recorder {

Child::Child(const std::string& what, const std::string& folder) {
  std::array<int, 2> pipe{};
  if (pipe2(pipe.data(), O_CLOEXEC) != 0) {
    std::abort();
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, pipe[1], STDOUT_FILENO);
  std::string program = T1000_RECORDER_CHILD;
  std::string first = what;
  std::string second = folder;
  char* arguments[] = {program.data(), first.data(), second.data(), nullptr};
  if (posix_spawn(&pid_, program.c_str(), &actions, nullptr, arguments,
                  environ) != 0) {
    pid_ = -1;
  }
  posix_spawn_file_actions_destroy(&actions);
  close(pipe[1]);
  output_ = fdopen(pipe[0], "r");
}

std::optional<std::string> Child::ReadLine() {
  std::string line;
  int c;
  while ((c = std::getc(output_)) != EOF && c != '\n') {
    line += static_cast<char>(c);
  }
  if (c == EOF && line.empty()) {
    return std::nullopt;
  }
  return line;
}

bool Child::WaitForCount(int number) {
  while (const auto line = ReadLine()) {
    if (std::atoi(line->c_str()) >= number) {
      return true;
    }
  }
  return false;
}

void Child::Kill() {
  if (pid_ > 0) {
    kill(pid_, SIGKILL);
    waitpid(std::exchange(pid_, -1), nullptr, 0);
  }
  if (output_) {
    std::fclose(std::exchange(output_, nullptr));
  }
}

}  // namespace t1000::recorder
