// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/viewer_link.h"

#include <cstddef>
#include <fstream>
#include <optional>
#include <sstream>
#include <string_view>

#include "commands/json.h"

namespace t1000 {
namespace {

// So that nothing in |text| has a meaning in an address.
std::string PercentEncode(std::string_view text) {
  constexpr std::string_view kPlain =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
  constexpr char kDigits[] = "0123456789ABCDEF";
  std::string encoded;
  for (const char letter : text) {
    if (kPlain.find(letter) != std::string_view::npos) {
      encoded += letter;
    } else {
      const auto byte = static_cast<unsigned char>(letter);
      encoded += '%';
      encoded += kDigits[byte >> 4];
      encoded += kDigits[byte & 15];
    }
  }
  return encoded;
}

}  // namespace

std::string ViewerLink(const std::string& url, const std::string& token) {
  // "ws://127.0.0.1:4000/api"
  const size_t host = url.find("://") + 3;
  return "http://" + url.substr(host, url.find('/', host) - host) +
         "/#token=" + PercentEncode(token);
}

FoundViewerLink FindViewerLink(const std::filesystem::path& runtime_directory) {
  const std::filesystem::path file = runtime_directory / "t1000/api.json";
  std::ifstream stream(file);
  if (!stream) {
    return {"", "there is no " + file.string() +
                    ". Start T1000 with \"t1000 serve --viewer\", or set "
                    "api.websocket.enabled to true in the configuration"};
  }
  std::ostringstream text;
  text << stream.rdbuf();
  const Json access = ParseJson(text.str()).value_or(Json());
  if (access.is_object()) {
    const auto url = access.find("url");
    const auto token = access.find("token");
    if (url != access.end() && url->is_string() && token != access.end() &&
        token->is_string()) {
      return {ViewerLink(*url, *token), ""};
    }
  }
  return {"", file.string() + " is not from this version of T1000"};
}

}  // namespace t1000
