// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_LOGIN_H_
#define T1000_DEVTOOLS_LOGIN_H_

#include <cstddef>
#include <functional>
#include <map>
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
  std::string realm;   // Whatever the server calls it, however long that is.

  bool operator==(const LoginChallenge&) const = default;
};

// "https://a.b:8443" of "https://a.b:8443/c?d". Empty if there is none.
std::string OriginOf(const std::string& url);

// The start of |realm|, for people.
std::string ShownRealm(const std::string& realm);

// Whether others in the network can read what is sent to |origin|.
bool IsReadableByOthers(const std::string& origin);

// "login", "origin", "realm", and "unencrypted" if that is "true": see
// IsReadableByOthers(). Errors, events and lists all have it in this form.
std::map<std::string, std::string> DescribeLogin(
    const std::string& login,
    const LoginChallenge& challenge);

// Listens while a page is loaded whose server wants a login, and may give it. A
// guest has no other way to do so, or to learn who asks: without this the load
// just fails. The browser remembers a login until its session ends.
//
// All requests for documents, and those to a server that gets an answer, stop
// meanwhile until this lets them go on. So it is there only for one load. Used
// on the core thread only.
class LoginAttempt final : public std::enable_shared_from_this<LoginAttempt> {
 public:
  struct Answer {
    LoginChallenge to;  // Nobody else gets it.
    Credentials credentials;
    // Asked right before that: whoever answers may not act any more. May be
    // null.
    std::function<bool()> may_give = {};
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
  // The page has loaded, or somebody has asked for another. Nobody gets the
  // answer after this.
  void Finish();

  // Whether a server may have got it.
  bool has_sent() const { return !sent_.empty(); }
  // Whether the browser has given it to the server of the page itself, and
  // that has not asked again.
  bool is_taken() const { return is_page_answered_ && !open_; }
  // Whether the server did not take it.
  bool was_wrong() const { return was_wrong_; }
  // What the page itself did not get an answer to, at last.
  const std::optional<LoginChallenge>& open() const { return open_; }

 private:
  void AnswerServer(const Json& parameters);

  const std::shared_ptr<ToolsChannel> channel_;
  std::optional<Answer> answer_;
  std::string main_frame_;
  std::set<std::string> answered_;  // Requests, each only once.
  std::set<std::string> sent_;      // Those that the browser did not refuse.
  bool is_page_answered_ = false;
  bool is_over_ = false;
  bool was_wrong_ = false;
  std::optional<LoginChallenge> open_;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_LOGIN_H_
