// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "check/report.h"

#include <cstddef>
#include <optional>
#include <vector>

#include "engine/ad_lists.h"

namespace t1000 {
namespace {

std::string UnicodeEscape(unsigned char code) {
  constexpr char kHex[] = "0123456789abcdef";
  return std::string("\\u00") + kHex[code >> 4] + kHex[code & 15];
}

struct Utf8Sequence {
  size_t length;  // Bytes to consume, also if invalid.
  bool valid;
};

// The bytes that may follow a UTF-8 lead byte. The narrower ranges for the
// first of them rule out overlong forms, surrogates and values above U+10FFFF.
struct Utf8Tail {
  size_t count;
  unsigned char first_min;
  unsigned char first_max;
};

std::optional<Utf8Tail> TailAfter(unsigned char lead) {
  if (lead < 0x80) {
    return Utf8Tail{0, 0, 0};
  }
  if (lead >= 0xc2 && lead <= 0xdf) {
    return Utf8Tail{1, 0x80, 0xbf};
  }
  if (lead >= 0xe0 && lead <= 0xef) {
    return Utf8Tail{2, static_cast<unsigned char>(lead == 0xe0 ? 0xa0 : 0x80),
                    static_cast<unsigned char>(lead == 0xed ? 0x9f : 0xbf)};
  }
  if (lead >= 0xf0 && lead <= 0xf4) {
    return Utf8Tail{3, static_cast<unsigned char>(lead == 0xf0 ? 0x90 : 0x80),
                    static_cast<unsigned char>(lead == 0xf4 ? 0x8f : 0xbf)};
  }
  return std::nullopt;
}

// |text| must not be empty.
Utf8Sequence FirstUtf8Sequence(std::string_view text) {
  const auto tail = TailAfter(static_cast<unsigned char>(text[0]));
  if (!tail) {
    return {1, false};
  }
  for (size_t i = 1; i <= tail->count; ++i) {
    const unsigned char min = i == 1 ? tail->first_min : 0x80;
    const unsigned char max = i == 1 ? tail->first_max : 0xbf;
    if (i >= text.size() || static_cast<unsigned char>(text[i]) < min ||
        static_cast<unsigned char>(text[i]) > max) {
      return {i, false};
    }
  }
  return {tail->count + 1, true};
}

// |character| is one valid UTF-8 sequence.
std::string EscapeCharacter(std::string_view character) {
  const auto lead = static_cast<unsigned char>(character[0]);
  if (lead == '"' || lead == '\\') {
    return "\\" + std::string(character);
  }
  if (lead < 0x20 || lead == 0x7f) {
    return UnicodeEscape(lead);
  }
  // U+0080 to U+009F are control characters, encoded as C2 80 to C2 9F.
  if (lead == 0xc2 && static_cast<unsigned char>(character[1]) <= 0x9f) {
    return UnicodeEscape(static_cast<unsigned char>(character[1]));
  }
  return std::string(character);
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

std::string GraphicsJson(const std::optional<Graphics>& graphics) {
  if (!graphics) {
    return "null";
  }
  return graphics->card.empty()
             ? "{\"draws\":\"cpu\",\"why\":" + JsonString(graphics->why_cpu) +
                   "}"
             : "{\"draws\":\"card\",\"card\":" + JsonString(graphics->card) +
                   "}";
}

std::string RecordingJson(const std::optional<std::string>& why_not) {
  if (!why_not) {
    return "null";
  }
  return why_not->empty()
             ? "{\"on\":true}"
             : "{\"on\":false,\"why\":" + JsonString(*why_not) + "}";
}

std::string SessionJson(const SessionOutcome& session) {
  return std::string("{\"active\":") + JsonBool(session.active) +
         ",\"last_state\":" + JsonString(session.last_state) +
         ",\"close_reason\":" +
         (session.close_reason ? JsonString(*session.close_reason) : "null") +
         "}";
}

std::string NavigationJson(const std::optional<CheckNavigation>& page) {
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

std::string PageText(const CheckNavigation& page) {
  return "Page: " + JsonString(page.url) + "\n  status: " +
         (page.status ? std::to_string(*page.status) : "none") +
         "\n  title: " + JsonString(page.title) + "\n";
}

}  // namespace

std::string JsonString(std::string_view text) {
  std::string json = "\"";
  while (!text.empty()) {
    const Utf8Sequence next = FirstUtf8Sequence(text);
    json += next.valid ? EscapeCharacter(text.substr(0, next.length))
                       : std::string("\\ufffd");
    text.remove_prefix(next.length);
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
  if (result.graphics) {
    text += "Pages are drawn on " +
            (result.graphics->card.empty()
                 ? "the CPU: " + result.graphics->why_cpu
                 : "the graphics card " + result.graphics->card) +
            "\n";
  }
  if (!result.ad_lists.empty()) {
    text += "Advertisements: " + result.ad_lists +
            (result.ad_blocking == AdBlocking::kStandard
                 ? ". The browser has refused to hide all of them"
                 : "") +
            "\n";
  }
  if (result.no_recording) {
    text += "Recording is " +
            (result.no_recording->empty() ? std::string("on")
                                          : "off: " + *result.no_recording) +
            "\n";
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
         ",\"graphics\":" + GraphicsJson(result.graphics) +
         ",\"ad_blocking\":" +
         (result.ad_blocking ? JsonString(NameOf(*result.ad_blocking))
                             : "null") +
         ",\"recording\":" + RecordingJson(result.no_recording) +
         ",\"session\":" + SessionJson(result.session) +
         ",\"navigation\":" + NavigationJson(result.navigation) +
         ",\"failure\":" + FailureJson(result.failure) + "}\n";
}

}  // namespace t1000
