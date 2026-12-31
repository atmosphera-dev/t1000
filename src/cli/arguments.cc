// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cli/arguments.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace t1000 {
namespace {

ParsedArguments ParseError(std::string message) {
  ParsedArguments parsed;
  parsed.error = std::move(message);
  return parsed;
}

ParsedArguments ParseCheckArguments(
    const std::vector<std::string_view>& words) {
  Arguments arguments;
  arguments.command = Command::kCheck;
  for (size_t i = 1; i < words.size(); ++i) {
    const std::string_view word = words[i];
    if (word == "--allow-unprotected") {
      arguments.check.allow_unprotected = true;
    } else if (word == "--json") {
      arguments.json = true;
    } else if (word == "--url" || word == "--timeout" ||
               word == "--screenshot") {
      if (++i == words.size() || words[i].empty()) {
        return ParseError(std::string(word) + " needs a value");
      }
      if (word == "--url") {
        arguments.check.url = words[i];
        continue;
      }
      if (word == "--screenshot") {
        arguments.check.screenshot = words[i];
        continue;
      }
      const auto timeout = ParseTimeout(words[i]);
      if (!timeout) {
        return ParseError("--timeout needs a whole number of seconds above 0");
      }
      arguments.check.timeout = *timeout;
    } else {
      return ParseError("unknown argument: " + std::string(word));
    }
  }
  if (!arguments.check.screenshot.empty() && arguments.check.url.empty()) {
    return ParseError("--screenshot needs --url");
  }
  ParsedArguments parsed;
  parsed.arguments = std::move(arguments);
  return parsed;
}

ParsedArguments ParseServeArguments(
    const std::vector<std::string_view>& words) {
  Arguments arguments;
  arguments.command = Command::kServe;
  for (size_t i = 1; i < words.size(); ++i) {
    if (words[i] == "--viewer") {
      arguments.serve.viewer = true;
      continue;
    }
    if (words[i] != "--config") {
      return ParseError("unknown argument: " + std::string(words[i]));
    }
    if (++i == words.size() || words[i].empty()) {
      return ParseError("--config needs a value");
    }
    arguments.serve.config = words[i];
  }
  ParsedArguments parsed;
  parsed.arguments = std::move(arguments);
  return parsed;
}

}  // namespace

std::optional<std::chrono::seconds> ParseTimeout(std::string_view text) {
  uint32_t value = 0;
  const char* end = text.data() + text.size();
  const auto [parsed_to, error] = std::from_chars(text.data(), end, value);
  if (error != std::errc() || parsed_to != end || value == 0) {
    return std::nullopt;
  }
  return std::chrono::seconds(value);
}

ParsedArguments ParseArguments(const std::vector<std::string_view>& words) {
  if (words.empty()) {
    return ParseError("no command given");
  }
  if (words[0] == "check") {
    return ParseCheckArguments(words);
  }
  if (words[0] == "serve") {
    return ParseServeArguments(words);
  }
  if (words[0] != "--version" && words[0] != "viewer") {
    return ParseError("unknown command: " + std::string(words[0]));
  }
  if (words.size() > 1) {
    return ParseError(std::string(words[0]) + " takes no arguments");
  }
  ParsedArguments parsed;
  parsed.arguments = Arguments();
  if (words[0] == "viewer") {
    parsed.arguments->command = Command::kViewer;
  }
  return parsed;
}

std::string UsageText() {
  return "usage: t1000 --version\n"
         "       t1000 check [--url URL] [--allow-unprotected] [--json]\n"
         "                   [--timeout SECONDS] [--screenshot FILE]\n"
         "       t1000 serve [--viewer] [--config FILE]\n"
         "       t1000 viewer\n";
}

}  // namespace t1000
