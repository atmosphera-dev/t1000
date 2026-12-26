// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_CALLER_H_
#define T1000_SESSION_CALLER_H_

#include <string>

namespace t1000 {

enum class CallerKind { kAgent, kPerson };

// Who asks for something. Two callers with the same label and kind are the same
// one, so whoever serves several people gives each connection its own label.
struct Caller {
  std::string label;
  CallerKind kind = CallerKind::kAgent;

  bool operator==(const Caller&) const = default;
};

// How the input of |caller| is marked. An agent and a person may have the same
// name.
inline std::string InputCaller(const Caller& caller) {
  return (caller.kind == CallerKind::kPerson ? "person " : "agent ") +
         caller.label;
}
// The label of that caller.
inline std::string NameInInput(const std::string& name) {
  const size_t space = name.find(' ');
  return space == std::string::npos ? name : name.substr(space + 1);
}
inline bool IsInputOfAgent(const std::string& name) {
  return name.starts_with("agent ");
}
inline bool IsInputOfPerson(const std::string& name) {
  return name.starts_with("person ");
}

}  // namespace t1000

#endif  // T1000_SESSION_CALLER_H_
