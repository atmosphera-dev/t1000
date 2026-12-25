// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CLI_ARGUMENTS_H_
#define T1000_CLI_ARGUMENTS_H_

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "check/result.h"
#include "serve/options.h"

namespace t1000 {

enum class Command { kVersion, kCheck, kServe, kViewer };

struct Arguments {
  Command command = Command::kVersion;
  GuestCheckOptions check;
  ServeOptions serve;
  bool json = false;
};

struct ParsedArguments {
  std::optional<Arguments> arguments;
  std::string error;  // Set when |arguments| is empty.
};

// |words| are the command line without the program name.
ParsedArguments ParseArguments(const std::vector<std::string_view>& words);

// A whole number of seconds from 1 to 4294967295.
std::optional<std::chrono::seconds> ParseTimeout(std::string_view text);

std::string UsageText();

}  // namespace t1000

#endif  // T1000_CLI_ARGUMENTS_H_
