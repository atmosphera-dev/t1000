// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/login.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>

#include "core/utf8.h"
#include "devtools/fields.h"

namespace t1000 {
namespace {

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
  // The browser leaves these out.
  for (const auto& [start_of, port] :
       {std::pair("http://", ":80"), std::pair("https://", ":443")}) {
    if (origin.starts_with(start_of) && origin.ends_with(port)) {
      origin.resize(origin.size() - std::string(port).size());
    }
  }
  return host.empty() ? "" : origin;
}

LoginAttempt::LoginAttempt(std::shared_ptr<ToolsChannel> channel,
                           std::optional<Answer> answer)
    : channel_(std::move(channel)), answer_(std::move(answer)) {}

void LoginAttempt::Start(std::function<void(bool works)> load) {
  channel_->Call("Page.getFrameTree", Json::object(),
                 [self = shared_from_this()](const ToolsAnswer& answer) {
                   self->main_frame_ = AsText(
                       Inside(answer.result, {"frameTree", "frame", "id"}));
                 });
  // The page may be sent on to any server.
  Json patterns = Json::array();
  patterns.push_back({{"urlPattern", "*"}, {"resourceType", "Document"}});
  if (answer_) {
    patterns.push_back(
        {{"urlPattern", EscapePattern(answer_->to.origin) + "/*"}});
  }
  channel_->Call(
      "Fetch.enable",
      {{"handleAuthRequests", true}, {"patterns", std::move(patterns)}},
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
  if (answer_) {
    answer_->credentials = {};
  }
  channel_->Call("Fetch.disable", Json::object(), nullptr);
}

void LoginAttempt::AnswerServer(const Json& parameters) {
  const Json& told = ObjectOf(parameters, "authChallenge");
  const std::string realm = TextOf(told, "realm");
  const std::string_view start = std::string_view(realm).substr(0, kMostRealm);
  const LoginChallenge challenge{
      OriginOf(TextOf(told, "origin")),
      std::string(start.substr(0, ValidUtf8Size(start)))};
  const std::string request = TextOf(parameters, "requestId");
  const bool is_proxy = TextOf(told, "source") == "Proxy";
  const bool is_meant = answer_ && !is_proxy && challenge == answer_->to;
  // A frame in the page is no reason to say that the page wants a login.
  const bool is_page = !main_frame_.empty() &&
                       TextOf(parameters, "resourceType") == "Document" &&
                       TextOf(parameters, "frameId") == main_frame_;
  Json response = {{"response", "CancelAuth"}};
  // Several requests may ask before the browser remembers the answer.
  if (is_meant && answered_.insert(request).second) {
    response = {{"response", "ProvideCredentials"},
                {"username", answer_->credentials.user},
                {"password", answer_->credentials.password}};
  } else if (is_page && !is_proxy && !challenge.origin.empty()) {
    was_wrong_ = is_meant;
    open_ = challenge;
  }
  channel_->Call(
      "Fetch.continueWithAuth",
      {{"requestId", request}, {"authChallengeResponse", std::move(response)}},
      nullptr);
}

}  // namespace t1000
