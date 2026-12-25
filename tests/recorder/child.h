// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_RECORDER_CHILD_H_
#define T1000_TESTS_RECORDER_CHILD_H_

#include <sys/types.h>

#include <cstdio>
#include <optional>
#include <string>

namespace t1000::recorder {

// A run of t1000_recorder_child, which records until it is killed or fails; see
// child_main.cc.
class Child {
 public:
  Child(const std::string& what, const std::string& folder);
  Child(const Child&) = delete;
  Child& operator=(const Child&) = delete;
  ~Child() { Kill(); }

  // The next line it prints, or nothing at its end.
  std::optional<std::string> ReadLine();

  // Reads lines until it has counted to |number|. False if it ended before.
  bool WaitForCount(int number);

  // Ends it at once (SIGKILL) and waits for that.
  void Kill();

 private:
  pid_t pid_ = -1;
  std::FILE* output_ = nullptr;
};

}  // namespace t1000::recorder

#endif  // T1000_TESTS_RECORDER_CHILD_H_
