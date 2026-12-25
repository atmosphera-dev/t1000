// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/report.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace t1000 {
namespace {

std::string UnicodeEscape(unsigned char code) {
  constexpr char kHex[] = "0123456789abcdef";
  return std::string("\\u00") + kHex[code >> 4] + kHex[code & 15];
}

// U+0080 to U+009F are control characters, encoded as C2 80 to C2 9F.
bool IsC1Control(std::string_view text, size_t index) {
  if (index + 1 >= text.size() || text[index] != '\xc2') {
    return false;
  }
  const auto next = static_cast<unsigned char>(text[index + 1]);
  return next >= 0x80 && next <= 0x9f;
}

const char* JsonBool(bool value) {
  return value ? "true" : "false";
}

std::string JsonStrings(const std::vector<std::string>& values) {
  std::string json = "[";
  for (const std::string& value : values) {
    json += (json.size() > 1 ? "," : "") + JsonString(value);
  }
  return json + "]";
}

std::string AbiJson(const AbiStatus& abi) {
  return std::string("{\"matches\":") + JsonBool(abi.matches) +
         ",\"actual\":" + JsonString(abi.actual) +
         ",\"expected\":" + JsonString(abi.expected) + "}";
}

std::string ProtectionJson(const std::optional<ProtectionReached>& reached) {
  if (!reached) {
    return "null";
  }
  return "{\"filesystem\":" + JsonString(reached->filesystem) +
         ",\"process_coverage\":" + JsonString(reached->process_coverage) +
         ",\"scratch\":" + JsonString(reached->scratch) +
         ",\"sandbox\":" + JsonString(reached->sandbox) +
         ",\"limits\":" + JsonString(reached->limits) + "}";
}

std::string SessionJson(const SessionOutcome& session) {
  return std::string("{\"active\":") + JsonBool(session.active) +
         ",\"last_state\":" + JsonString(session.last_state) +
         ",\"close_reason\":" +
         (session.close_reason ? JsonString(*session.close_reason) : "null") +
         "}";
}

std::string NavigationJson(const std::optional<NavigationOutcome>& page) {
  if (!page) {
    return "null";
  }
  return "{\"url\":" + JsonString(page->url) + ",\"status\":" +
         (page->status ? std::to_string(*page->status) : "null") +
         ",\"title\":" + JsonString(page->title) + "}";
}

std::string FailureJson(const std::optional<Failure>& failure) {
  if (!failure) {
    return "null";
  }
  return "{\"reason\":" + JsonString(FailureName(failure->reason)) +
         ",\"message\":" + JsonString(failure->message) + "}";
}

std::string JoinWords(const std::vector<std::string>& words) {
  std::string text;
  for (const std::string& word : words) {
    text += (text.empty() ? "" : ", ") + word;
  }
  return text.empty() ? "none" : text;
}

std::string PageText(const NavigationOutcome& page) {
  return "Page: " + JsonString(page.url) + "\n  status: " +
         (page.status ? std::to_string(*page.status) : "none") +
         "\n  title: " + JsonString(page.title) + "\n";
}

}  // namespace

std::string JsonString(std::string_view text) {
  std::string json = "\"";
  for (size_t i = 0; i < text.size(); ++i) {
    const auto byte = static_cast<unsigned char>(text[i]);
    if (byte == '"' || byte == '\\') {
      json += '\\';
      json += text[i];
    } else if (byte < 0x20 || byte == 0x7f) {
      json += UnicodeEscape(byte);
    } else if (IsC1Control(text, i)) {
      json += UnicodeEscape(static_cast<unsigned char>(text[++i]));
    } else {
      json += text[i];
    }
  }
  return json + "\"";
}

std::string TextReport(const GuestCheckResult& result) {
  std::string text = std::string("Alloy build: ") +
                     (result.abi.matches ? "ok" : "wrong") + "\n";
  if (result.protection) {
    text += "Protection: " + result.protection->filesystem +
            "\nCapabilities: " + JoinWords(result.capabilities) + "\n";
  }
  if (result.session.started) {
    text += "Session: " +
            (result.session.close_reason
                 ? "ended (" + *result.session.close_reason + ")"
                 : std::string("still running")) +
            "\n";
  }
  if (result.navigation) {
    text += PageText(*result.navigation);
  }
  if (!result.failure) {
    return text + "Result: ok\n";
  }
  return text + "Result: failed (" +
         std::string(FailureName(result.failure->reason)) + ")\n" +
         result.failure->message + "\n";
}

std::string JsonReport(const GuestCheckResult& result) {
  return std::string("{\"ok\":") + JsonBool(!result.failure) +
         ",\"abi\":" + AbiJson(result.abi) +
         ",\"protection\":" + ProtectionJson(result.protection) +
         ",\"capabilities\":" + JsonStrings(result.capabilities) +
         ",\"session\":" + SessionJson(result.session) +
         ",\"navigation\":" + NavigationJson(result.navigation) +
         ",\"failure\":" + FailureJson(result.failure) + "}\n";
}

}  // namespace t1000
