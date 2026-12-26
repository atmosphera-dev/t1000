// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/login.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace t1000 {
namespace {

std::string TextOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_string() ? found->get<std::string>()
                                                     : "";
}

// |text| for the pattern of "Fetch.enable", where some letters stand for
// others.
std::string EscapePattern(const std::string& text) {
  std::string escaped;
  for (const char letter : text) {
    if (letter == '*' || letter == '?' || letter == '\\') {
      escaped += '\\';
    }
    escaped += letter;
  }
  return escaped;
}

}  // namespace

std::string OriginOf(const std::string& url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos || scheme == 0) {
    return "";
  }
  const size_t start = scheme + 3;
  const size_t end = std::min(url.find_first_of("/?#", start), url.size());
  std::string host = url.substr(start, end - start);
  // A name and a password may be in front.
  if (const size_t at = host.rfind('@'); at != std::string::npos) {
    host = host.substr(at + 1);
  }
  std::string origin = url.substr(0, start) + host;
  std::transform(origin.begin(), origin.end(), origin.begin(),
                 [](unsigned char letter) { return std::tolower(letter); });
  return host.empty() ? "" : origin;
}

LoginAttempt::LoginAttempt(std::shared_ptr<ToolsChannel> channel,
                           std::string origin,
                           Credentials credentials)
    : channel_(std::move(channel)),
      origin_(std::move(origin)),
      credentials_(std::move(credentials)) {}

void LoginAttempt::Start(std::function<void(bool works)> load) {
  // Also other servers, to which this one may send the page on.
  channel_->Call("Fetch.enable",
                 {{"handleAuthRequests", true},
                  {"patterns",
                   {{{"urlPattern", EscapePattern(origin_) + "/*"}},
                    {{"urlPattern", "*"}, {"resourceType", "Document"}}}}},
                 [load = std::move(load)](const ToolsAnswer& answer) {
                   load(answer.state == ToolsAnswer::State::kDone);
                 });
}

void LoginAttempt::OnEvent(const std::string& method, const Json& parameters) {
  if (method == "Fetch.requestPaused") {
    channel_->Call("Fetch.continueRequest",
                   {{"requestId", TextOf(parameters, "requestId")}}, nullptr);
  } else if (method == "Fetch.authRequired") {
    AnswerServer(parameters);
  }
}

void LoginAttempt::Finish() {
  credentials_ = {};
  channel_->Call("Fetch.disable", Json::object(), nullptr);
}

void LoginAttempt::AnswerServer(const Json& parameters) {
  const Json challenge = parameters.value("authChallenge", Json::object());
  const std::string asking =
      challenge.is_object() ? OriginOf(TextOf(challenge, "origin")) : "";
  const bool is_page = TextOf(parameters, "resourceType") == "Document";
  Json response = {{"response", "CancelAuth"}};
  if (asking != origin_ || TextOf(challenge, "source") == "Proxy") {
    // Something in the page may come from anywhere.
    if (is_page && state_ == State::kNotAsked) {
      state_ = State::kElsewhere;
      elsewhere_ = asking;
    }
  } else if (state_ == State::kNotAsked) {
    state_ = State::kAnswered;
    response = {{"response", "ProvideCredentials"},
                {"username", credentials_.user},
                {"password", credentials_.password}};
    credentials_ = {};
  } else if (is_page) {
    state_ = State::kWrong;
  }
  channel_->Call("Fetch.continueWithAuth",
                 {{"requestId", TextOf(parameters, "requestId")},
                  {"authChallengeResponse", std::move(response)}},
                 nullptr);
}

}  // namespace t1000
