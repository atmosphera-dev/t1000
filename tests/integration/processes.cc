// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "processes.h"

#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace t1000 {
namespace {

std::vector<Process> AllProcesses() {
  std::vector<Process> all;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator("/proc")) {
    const std::string name = entry.path().filename();
    if (name.find_first_not_of("0123456789") != std::string::npos) {
      continue;
    }
    // "ID (NAME) STATE PARENT ...", where NAME may hold anything.
    const std::string stat = ReadFile(entry.path() / "stat");
    const size_t end = stat.rfind(')');
    if (end == std::string::npos) {
      continue;  // It has just gone.
    }
    Process process;
    process.id = std::stoi(name);
    std::string state;
    std::istringstream(stat.substr(end + 1)) >> state >> process.parent;
    process.command = ReadFile(entry.path() / "cmdline");
    std::replace(process.command.begin(), process.command.end(), '\0', ' ');
    all.push_back(process);
  }
  return all;
}

bool Contains(const std::string& text, const char* part) {
  return text.find(part) != std::string::npos;
}

// Sandboxed page processes are forked by the last of the zygotes, which itself
// comes from one, and keep its command line. The other processes with that
// command line have children.
bool IsRenderer(const Process& process, const std::vector<Process>& all) {
  if (!Contains(process.command, "--type=zygote") ||
      Contains(process.command, "--no-zygote-sandbox")) {
    return false;
  }
  return std::none_of(all.begin(), all.end(), [&](const Process& other) {
    return other.parent == process.id;
  });
}

bool IsEngine(const Process& process, const std::vector<Process>&) {
  return Contains(process.command, "alloy_guest_engine") &&
         !Contains(process.command, "--type=");
}

bool HasThread(pid_t process, const std::string& name) {
  std::error_code error;
  const std::string tasks = "/proc/" + std::to_string(process) + "/task";
  for (std::filesystem::directory_iterator task(tasks, error), end;
       !error && task != end; task.increment(error)) {
    if (ReadFile(task->path() / "comm") == name + "\n") {
      return true;
    }
  }
  return false;
}

template <typename Matches>
size_t SignalBelow(pid_t ancestor, int signal, const Matches& matches) {
  size_t reached = 0;
  const std::vector<Process> all = Descendants(ancestor);
  for (const Process& process : all) {
    if (matches(process, all) && kill(process.id, signal) == 0) {
      ++reached;
    }
  }
  return reached;
}

}  // namespace

std::string ReadFile(const std::string& path) {
  // Reading through an iterator would throw on a read error; this does not.
  std::ostringstream text;
  text << std::ifstream(path).rdbuf();
  return text.str();
}

std::vector<Process> Descendants(pid_t ancestor) {
  const std::vector<Process> all = AllProcesses();
  std::vector<Process> found;
  std::vector<pid_t> parents{ancestor};
  while (!parents.empty()) {
    const pid_t parent = parents.back();
    parents.pop_back();
    for (const Process& process : all) {
      if (process.parent == parent) {
        found.push_back(process);
        parents.push_back(process.id);
      }
    }
  }
  return found;
}

std::vector<pid_t> Children() {
  std::vector<pid_t> children;
  for (const Process& process : Descendants(getpid())) {
    if (process.parent == getpid()) {
      children.push_back(process.id);
    }
  }
  return children;
}

size_t KillRenderers(pid_t session) {
  return SignalBelow(session, SIGKILL, IsRenderer);
}

size_t KillDrawer(pid_t session) {
  return SignalBelow(session, SIGKILL, [](const Process& process, const auto&) {
    return HasThread(process.id, "VizCompositorTh");
  });
}

size_t KillEngine(pid_t session) {
  return SignalBelow(session, SIGKILL, IsEngine);
}

size_t StopEngine(pid_t session) {
  return SignalBelow(session, SIGSTOP, IsEngine);
}

size_t OpenFileCount() {
  const std::filesystem::directory_iterator files("/proc/self/fd");
  return static_cast<size_t>(std::distance(begin(files), end(files)));
}

}  // namespace t1000
