// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_LIVE_H_
#define T1000_API_LIVE_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "api/input.h"
#include "api/packet.h"
#include "api/pictures.h"
#include "api/sound.h"
#include "commands/command.h"
#include "commands/event_bus.h"
#include "commands/session_services.h"
#include "core/task_queue.h"
#include "session/caller.h"

namespace t1000 {

// A connection, as LiveTabs knows it.
struct LiveClient {
  Caller caller;
  bool local = false;  // On the Unix socket, which can carry files.
  // From any thread.
  std::function<void(ApiMessage)> send;
};

// What clients do with tabs besides calling commands: they watch them, listen
// to them, and pass on a person's input. These are no commands, because
// hundreds of them come in a second, and nobody wants to hear of each. Input is
// only for people.
//
// Used on the core thread only, but for IsMethod().
class LiveTabs : public std::enable_shared_from_this<LiveTabs> {
 public:
  // Pictures are made on |background|.
  static std::shared_ptr<LiveTabs> Create(
      SessionServices services,
      EventBus& events,
      std::shared_ptr<TaskQueue> background);
  LiveTabs(const LiveTabs&) = delete;
  LiveTabs& operator=(const LiveTabs&) = delete;

  static bool IsMethod(std::string_view method);

  // |done| is empty if the client wants no answer.
  void Handle(const LiveClient& client,
              const std::string& method,
              const Json& parameters,
              CommandDone done);

  // Runs |call|, which calls |command| with |parameters|, when all input that
  // the client has sent before to the same session is over. If some of that
  // fails while a command waits that lets agents see the page again,
  // |refused| gets the reason instead.
  void CallInOrder(const Caller& caller,
                   const std::string& command,
                   const Json& parameters,
                   std::function<void()> call,
                   CommandDone refused);
  // Runs all calls that wait, now, and lets none wait from now on. For the end.
  void StopWaiting();

  // The client has left.
  void Forget(const Caller& caller);

 private:
  LiveTabs(SessionServices services, std::shared_ptr<TaskQueue> background);

  struct Subscription {
    std::string tab;
    std::string session;
    std::shared_ptr<PictureStream> stream;
    std::shared_ptr<void> watch;  // Keeps the session from ending unused.
    // What was sent, each with the number of the first picture that was like
    // this, and the number of the last one.
    std::vector<std::pair<uint64_t, SentPicture>> pictures;
    uint64_t last_picture = 0;
  };
  struct SoundSubscription {
    std::shared_ptr<SoundStream> stream;
    std::shared_ptr<void> watch;  // As above.
  };
  struct Client {
    LiveClient self;
    std::map<uint64_t, Subscription> subscriptions;
    std::map<uint64_t, SoundSubscription> sounds;
    // The pictures it has not given back: subscription and number.
    std::set<std::pair<uint64_t, uint64_t>> lent;
    std::map<std::string, std::shared_ptr<LiveInput>> inputs;  // By session.
  };

  Client* Find(const std::string& label);
  static std::optional<SentPicture> FindPicture(
      const Subscription& subscription,
      uint64_t number);
  // Why |caller| may not watch the tab now, or nothing.
  std::optional<CommandResult> Refuse(const Caller& caller,
                                      const std::string& session) const;

  void Subscribe(const LiveClient& client,
                 const Json& parameters,
                 CommandDone done);
  void Watch(const LiveClient& client,
             const std::string& session,
             const PictureOptions& options,
             const std::shared_ptr<TabFeed>& feed,
             const CommandDone& done);
  PictureStream::Host HostFor(const LiveClient& client,
                              const std::string& session,
                              const std::string& tab,
                              uint64_t id);
  void SubscribeToSound(const LiveClient& client,
                        const Json& parameters,
                        CommandDone done);
  void Listen(const LiveClient& client,
              const std::string& session,
              const std::string& tab,
              const std::shared_ptr<TabFeed>& feed,
              const CommandDone& done);
  // "pictures.next" and the like.
  CommandResult HandlePictures(Client& client,
                               const std::string& method,
                               const Json& parameters);
  void HandleInput(Client& client,
                   const std::string& method,
                   const Json& parameters,
                   CommandDone done);
  void EndSubscription(Client& client, uint64_t id);
  // The session that the parameters of a command name, or "".
  std::string SessionIn(const Json& parameters) const;
  // Whether the client may get another picture in shared memory. Those that are
  // being made count, or several subscriptions would go beyond the limit.
  static bool HasRoom(const Client& client);
  void ContinueAll();
  // A picture that counted has not been sent.
  void ContinueAllSoon();
  void FlushNotes();
  // A page has read what is in the clipboard of its session.
  void ClipboardRead(const std::string& session, const std::string& tab);

  const SessionServices services_;
  const std::shared_ptr<TaskQueue> background_;
  std::map<std::string, Client> clients_;  // By label, which no two share.
  uint64_t last_subscription_ = 0;         // Of either kind.
  bool stopping_ = false;
};

}  // namespace t1000

#endif  // T1000_API_LIVE_H_
