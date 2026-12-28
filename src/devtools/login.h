// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_LOGIN_H_
#define T1000_DEVTOOLS_LOGIN_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "commands/json.h"
#include "devtools/channel.h"

namespace t1000 {

struct Credentials {
  std::string user;
  std::string password;
};

// Who wants a user name and a password by HTTP, and for what.
struct LoginChallenge {
  std::string origin;  // See OriginOf().
  std::string realm;   // Whatever the server calls it. The start of a long one.

  bool operator==(const LoginChallenge&) const = default;
};

// "https://a.b:8443" of "https://a.b:8443/c?d". Empty if there is none.
std::string OriginOf(const std::string& url);

// Listens while a page is loaded whose server wants a login, and may give it. A
// guest has no other way to do so, or to learn who asks: without this the load
// just fails. The browser remembers a login until its session ends.
//
// All requests for documents, and those to a server that gets an answer, stop
// meanwhile until this lets them go on. So it is there only for one load. Used
// on the core thread only.
class LoginAttempt final : public std::enable_shared_from_this<LoginAttempt> {
 public:
  static constexpr size_t kMostRealm = 200;  // Bytes.

  struct Answer {
    LoginChallenge to;  // Nobody else gets it.
    Credentials credentials;
  };

  // Without an |answer|, this only finds out who asks.
  LoginAttempt(std::shared_ptr<ToolsChannel> channel,
               std::optional<Answer> answer);
  LoginAttempt(const LoginAttempt&) = delete;
  LoginAttempt& operator=(const LoginAttempt&) = delete;

  // Calls |load| when the page can be loaded, with false if this cannot help.
  void Start(std::function<void(bool works)> load);
  // All events of the tools go through here until the end.
  void OnEvent(const std::string& method, const Json& parameters);
  // The page has loaded, or not.
  void Finish();

  bool has_answer() const { return answer_.has_value(); }
  // Whether anybody got it.
  bool has_sent() const { return !answered_.empty(); }
  // Whether the server did not take it.
  bool was_wrong() const { return was_wrong_; }
  // What the page itself did not get an answer to, at last.
  const std::optional<LoginChallenge>& open() const { return open_; }

 private:
  void AnswerServer(const Json& parameters);

  const std::shared_ptr<ToolsChannel> channel_;
  std::optional<Answer> answer_;
  std::string main_frame_;
  std::set<std::string> answered_;  // Requests that got the answer.
  bool was_wrong_ = false;
  std::optional<LoginChallenge> open_;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_LOGIN_H_
