// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_LOGIN_H_
#define T1000_DEVTOOLS_LOGIN_H_

#include <functional>
#include <memory>
#include <set>
#include <string>

#include "commands/json.h"
#include "devtools/channel.h"

namespace t1000 {

struct Credentials {
  std::string user;
  std::string password;
};

// "https://a.b:8443" of "https://a.b:8443/c?d". Empty if there is none.
std::string OriginOf(const std::string& url);

// Answers one server that asks for a user name and a password by HTTP, while a
// page is loaded again. A guest has no other way to do so: without this the
// load fails. The browser remembers the answer until its session ends.
//
// Each request to that server stops meanwhile until this lets it go on, so it
// is there only for one load. Used on the core thread only.
class LoginAttempt final : public std::enable_shared_from_this<LoginAttempt> {
 public:
  // What has come of it so far.
  enum class State {
    kNotAsked,   // Nobody has asked for a login.
    kAnswered,   // And has not asked again for the same request.
    kWrong,      // The server has asked again.
    kElsewhere,  // Another server has asked. It got nothing, see |elsewhere|.
  };

  LoginAttempt(std::shared_ptr<ToolsChannel> channel,
               std::string origin,
               Credentials credentials);
  LoginAttempt(const LoginAttempt&) = delete;
  LoginAttempt& operator=(const LoginAttempt&) = delete;

  // Calls |load| when the page can be loaded, with false if this cannot help.
  void Start(std::function<void(bool works)> load);
  // All events of the tools go through here until the end.
  void OnEvent(const std::string& method, const Json& parameters);
  // The page has loaded, or not.
  void Finish();

  State state() const { return state_; }
  const std::string& elsewhere() const { return elsewhere_; }

 private:
  void AnswerServer(const Json& parameters);

  const std::shared_ptr<ToolsChannel> channel_;
  const std::string origin_;
  Credentials credentials_;         // Empty after the end.
  std::set<std::string> answered_;  // Requests that got them.
  State state_ = State::kNotAsked;
  std::string elsewhere_;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_LOGIN_H_
