// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_CALL_GUARD_H_
#define T1000_COMMANDS_CALL_GUARD_H_

#include <memory>
#include <optional>
#include <string>

#include "commands/command.h"

namespace t1000 {

// One call, from its start to its answer.
class GuardedCall {
 public:
  virtual ~GuardedCall() = default;

  // The session the parameters name, by itself or through a tab, also if it has
  // ended. "" if they name none that has ever been.
  virtual const std::string& session() const = 0;

  // Why a command with this use may not run now, or nothing.
  virtual std::optional<CommandResult> Refuse(PageUse use) = 0;

  // The command begins, and |reply| answers the call. The guard may do so
  // itself later, if something keeps the command from ever ending.
  virtual void Begin(CommandDone /*reply*/) {}

  // Whether plugins may hear now what the call was given and what it returned.
  virtual bool MayBeTold() const = 0;

  // What the caller gets instead of |result|, if it may not have all of it.
  virtual CommandResult Filter(CommandResult result) const = 0;

  // Adds what else the caller should know.
  virtual void AddEvents(CommandResult& result) = 0;
};

// Decides for each call what it may do and who may know. Used on the core
// thread only.
class CallGuard {
 public:
  virtual ~CallGuard() = default;
  // |call| has everything but its session.
  virtual std::unique_ptr<GuardedCall> Start(const CommandCall& call) = 0;
};

}  // namespace t1000

#endif  // T1000_COMMANDS_CALL_GUARD_H_
