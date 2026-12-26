// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_CONNECTION_H_
#define T1000_API_CONNECTION_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "api/outbox.h"
#include "api/protocol.h"
#include "commands/registry.h"
#include "session/caller.h"

namespace t1000 {

class ApiConnection;

// What connections need of T1000. Everything here and below happens on the one
// thread of the API.
class ApiHost {
 public:
  virtual ~ApiHost() = default;

  // Never the same twice.
  virtual uint64_t NextNumber() = 0;
  virtual std::string Version() const = 0;
  // |done| is called later, and not at all once T1000 has stopped.
  virtual void Call(const Caller& caller,
                    const std::string& command,
                    Json parameters,
                    CommandDone done) = 0;
  // The same for a method of LiveTabs. |done| is empty if the client wants no
  // answer.
  virtual void CallLive(ApiConnection& connection,
                        const std::string& method,
                        Json parameters,
                        CommandDone done) = 0;
  virtual void OnSubscribed() = 0;
  // The connection has ended. |caller| is null if it never said hello.
  virtual void OnGone(const ApiConnection& connection,
                      const Caller* caller) = 0;
  virtual void Log(const std::string& message) = 0;
};

// Carries the messages of one connection, over whatever it is.
//
// Between a read that ended and the next write nothing may be going on, so it
// is not enough that operations keep a carrier alive: who holds the connection
// from HoldWithCarrier() also holds the carrier.
class ApiCarrier {
 public:
  virtual ~ApiCarrier() = default;

  // Whether a message can bring a file along.
  virtual bool CarriesFiles() const { return false; }

  // Calls the connection's OnSent() when it can take the next one. There is
  // only one at a time.
  virtual void Send(ApiMessage message) = 0;
  // Ends the connection, after what was sent or at once. OnClosed() follows.
  // Neither calls the connection from inside.
  virtual void Finish() = 0;
  virtual void Cut() = 0;
};

// One client of the public API: the hello, its requests, and what waits for it.
// Belongs to its carrier, which must be there until OnClosed().
class ApiConnection : public std::enable_shared_from_this<ApiConnection> {
 public:
  // |token| is what the hello must show. Empty: nothing.
  ApiConnection(ApiHost& host,
                ApiCarrier& carrier,
                std::string token = "",
                const OutboxLimits& limits = {});
  ApiConnection(const ApiConnection&) = delete;
  ApiConnection& operator=(const ApiConnection&) = delete;

  // For the carrier:

  // Whether messages are still of interest, and how long they may be. Both may
  // change with each message.
  bool Reads() const;
  size_t MaxMessage() const;
  void OnMessage(std::string_view text);
  // Something came that is no message at all.
  void OnBadMessage(const std::string& problem);
  bool HasSaidHello() const { return greeted_; }
  // The client has shown the token already, so the hello need not.
  void OnTokenShown() { token_.clear(); }
  void OnSent();
  // Nothing more goes in or out. Does nothing the second time.
  void OnClosed();
  // Says why and ends the connection.
  void Refuse(const CommandError& error);

  // For the server:

  bool HasSubscribed() const { return !prefixes_.empty(); }
  // Also whether it may have it.
  bool Wants(const Event& event) const;
  // |message| is an event it wants.
  void SendEvent(ApiMessage message);
  // Something that it has asked for and that must not get lost.
  void Send(ApiMessage message);
  // Who it is, once it has said hello.
  const Caller& caller() const { return caller_; }
  bool CarriesFiles() const { return carrier_.CarriesFiles(); }
  // Takes no more messages. Answers still go out.
  void StopReading() { takes_messages_ = false; }
  // Ends the connection after what is waiting.
  void Finish();
  void Cut();

 private:
  enum class State { kGreeting, kOpen, kFinishing, kEnding, kClosed };

  void Greet(const ApiRequest& request);
  void Handle(ApiRequest request);
  void Subscribe(const ApiRequest& request);

  // Sends nothing if the client wants no answer.
  void Answer(const Json& id, const CommandResult& result);
  // Also ends the connection if the client has not said hello yet.
  void Fail(const Json& id, const CommandError& error);
  void SendAnswer(const Json& id, const CommandResult& result);

  // |added| tells whether the outbox took the message.
  void AfterAdding(bool added);
  void SendNext();

  ApiHost& host_;
  ApiCarrier& carrier_;
  std::string token_;
  Outbox outbox_;
  State state_ = State::kGreeting;
  bool takes_messages_ = true;
  bool sending_ = false;
  bool greeted_ = false;
  Caller caller_;  // Set by the hello.
  std::vector<std::string> prefixes_;
};

// The connection as something that keeps |carrier| alive.
template <typename Carrier>
std::shared_ptr<ApiConnection> HoldWithCarrier(
    const std::shared_ptr<Carrier>& carrier) {
  return {carrier, &carrier->connection()};
}

}  // namespace t1000

#endif  // T1000_API_CONNECTION_H_
