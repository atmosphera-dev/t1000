// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/live.h"

#include <algorithm>
#include <cstddef>
#include <variant>
#include <vector>

#include "commands/session_problems.h"
#include "session/clock_request.h"
#include "session/session_manager.h"
#include "session/sharing.h"

namespace t1000 {
namespace {

// How many pictures in shared memory a client can have at a time.
constexpr size_t kMaxLent = 3;

constexpr char kSubscribe[] = "pictures.subscribe";
constexpr char kNext[] = "pictures.next";
constexpr char kChange[] = "pictures.change";
constexpr char kRelease[] = "pictures.release";
constexpr char kUnsubscribe[] = "pictures.unsubscribe";
constexpr char kSubscribeSound[] = "sound.subscribe";
constexpr char kUnsubscribeSound[] = "sound.unsubscribe";

bool IsInput(std::string_view method) {
  return method == "input.pointer" || method == "input.wheel" ||
         method == "input.key" || method == "input.text" ||
         method == "input.paste";
}

// Counts as somebody who watches the session.
class Watch {
 public:
  explicit Watch(std::shared_ptr<SessionManager> manager)
      : manager_(std::move(manager)) {}
  Watch(const Watch&) = delete;
  Watch& operator=(const Watch&) = delete;
  ~Watch() {
    if (watcher_) {
      manager_->RemoveWatcher(*watcher_);
    }
  }

  static std::shared_ptr<Watch> Start(std::shared_ptr<SessionManager> manager,
                                      const std::string& session) {
    const auto watch = std::make_shared<Watch>(manager);
    manager->AddWatcher(session, [manager, weak = std::weak_ptr(watch)](
                                     std::optional<WatcherId> watcher) {
      if (const auto still = weak.lock()) {
        still->watcher_ = watcher;
      } else if (watcher) {
        manager->RemoveWatcher(*watcher);
      }
    });
    return watch;
  }

 private:
  const std::shared_ptr<SessionManager> manager_;
  std::optional<WatcherId> watcher_;
};

// The number |name| in |parameters|, or 0, which nothing has.
uint64_t NumberIn(const Json& parameters, const char* name) {
  if (parameters.is_object()) {
    const auto found = parameters.find(name);
    if (found != parameters.end() && found->is_number_integer() &&
        *found >= 0) {
      return *found;
    }
  }
  return 0;
}

CommandResult FailedWith(const CommandError& error) {
  CommandResult result;
  result.error = error;
  return result;
}

// Whether agents see the page again after this |command|. A person calls it in
// the belief that what they sent before is done.
bool ShowsAgents(std::string_view command) {
  return command == "control.give" || command == "blindfold.off";
}

// Agents have commands that do the same, whose guard keeps from them what came
// of it under a blindfold. This has none.
CommandResult InputIsForPeople() {
  return Failed(
      "only-people",
      "This passes on what a person does with a mouse and a keyboard, "
      "so only a client of the kind \"person\" can use it. Use "
      "page.act, page.click, page.type, page.press and the other "
      "commands of \"page.\".");
}

// |start| is the method that makes one.
CommandResult UnknownSubscription(const char* start = kSubscribe) {
  return Failed("unknown-subscription",
                std::string("There is no such subscription, or its tab is "
                            "gone. Start one with ") +
                    start + ".");
}

// Input for a subscription that is not there, for example because its tab has
// just closed. The person has to hear of it before they let agents go on.
void RefuseInput(const LiveClient& client,
                 const std::string& method,
                 const Json& parameters,
                 const CommandDone& done) {
  const CommandResult problem = UnknownSubscription();
  if (done) {
    return done(problem);
  }
  // Any place will do, as there is no picture any more.
  const auto read = ReadLiveInput(
      method, parameters, [](uint64_t) { return PictureSize{1, 1, 1, 1}; });
  const auto* const action = std::get_if<LiveAction>(&read);
  const uint64_t subscription = NumberIn(parameters, "subscription");
  // Those with wrong parameters are not told of.
  if (action && IsMissed(*action) && subscription != 0) {
    client.send(InputFailed(subscription, *problem.error, 1));
  }
}

}  // namespace

std::shared_ptr<LiveTabs> LiveTabs::Create(
    SessionServices services,
    EventBus& events,
    std::shared_ptr<TaskQueue> background) {
  const std::shared_ptr<LiveTabs> live(
      new LiveTabs(std::move(services), std::move(background)));
  live->services_.manager->AddNoticeObserver(
      [weak = std::weak_ptr(live)](const std::string& session,
                                   const PageNotice& notice) {
        const auto still = weak.lock();
        if (still && notice.kind == "clipboard.read") {
          still->ClipboardRead(session, notice.tab);
        }
      });
  // Agents may see again when a blindfold ends.
  events.AddObserver([weak = std::weak_ptr(live)](const Event& event) {
    const auto still = weak.lock();
    if (still && event.name == "blindfold.off") {
      still->ContinueAll();
    } else if (still && event.name == "call.started") {
      // It may be about what a person has just done, or start a blindfold.
      still->FlushNotes();
    }
  });
  return live;
}

LiveTabs::LiveTabs(SessionServices services,
                   std::shared_ptr<TaskQueue> background)
    : services_(std::move(services)), background_(std::move(background)) {}

bool LiveTabs::IsMethod(std::string_view method) {
  return method == kSubscribe || method == kNext || method == kChange ||
         method == kRelease || method == kUnsubscribe ||
         method == kSubscribeSound || method == kUnsubscribeSound ||
         IsInput(method);
}

void LiveTabs::Handle(const LiveClient& client,
                      const std::string& method,
                      const Json& parameters,
                      CommandDone done) {
  Client* const known = Find(client.caller.label);
  if (IsInput(method) && client.caller.kind != CallerKind::kPerson) {
    if (done) {
      done(InputIsForPeople());
    }
    return;
  }
  if (IsInput(method)) {
    // These need to know whether there will be an answer.
    return known ? HandleInput(*known, method, parameters, std::move(done))
                 : RefuseInput(client, method, parameters, done);
  }
  if (!done) {
    done = [](const CommandResult&) {};
  }
  if (method == kSubscribe) {
    Subscribe(client, parameters, std::move(done));
  } else if (method == kSubscribeSound) {
    SubscribeToSound(client, parameters, std::move(done));
  } else if (method == kUnsubscribeSound) {
    const bool was_there =
        known && known->sounds.erase(NumberIn(parameters, "subscription")) > 0;
    done(was_there ? Succeeded(Json::object())
                   : UnknownSubscription(kSubscribeSound));
  } else if (known) {
    done(HandlePictures(*known, method, parameters));
  } else {
    done(UnknownSubscription());
  }
}

void LiveTabs::CallInOrder(const Caller& caller,
                           const std::string& command,
                           const Json& parameters,
                           std::function<void()> call,
                           CommandDone refused) {
  const Client* const client = Find(caller.label);
  if (client && !stopping_) {
    const auto input = client->inputs.find(SessionIn(parameters));
    if (input != client->inputs.end()) {
      return input->second->AddTask(
          std::move(call), ShowsAgents(command) ? std::move(refused) : nullptr);
    }
  }
  call();
}

void LiveTabs::StopWaiting() {
  stopping_ = true;
  for (const auto& [label, client] : clients_) {
    for (const auto& [session, input] : client.inputs) {
      input->RunTasks();
    }
  }
}

void LiveTabs::Forget(const Caller& caller) {
  const auto found = clients_.find(caller.label);
  if (found == clients_.end()) {
    return;
  }
  const Client client = std::move(found->second);
  clients_.erase(found);
  for (const auto& [session, input] : client.inputs) {
    // What still waits goes with the client: input, and commands that were to
    // come after it. Nobody can tell any more whether the input arrives.
    input->FlushNotes();
  }
}

LiveTabs::Client* LiveTabs::Find(const std::string& label) {
  const auto found = clients_.find(label);
  return found == clients_.end() ? nullptr : &found->second;
}

std::optional<SentPicture> LiveTabs::FindPicture(
    const Subscription& subscription,
    uint64_t number) {
  std::optional<SentPicture> found;
  if (number <= subscription.last_picture) {
    for (const auto& [first, picture] : subscription.pictures) {
      if (first <= number) {
        found = picture;
      }
    }
  }
  return found;
}

std::optional<CommandResult> LiveTabs::Refuse(
    const Caller& caller,
    const std::string& session) const {
  if (session.empty()) {
    return UnknownTab();
  }
  if (services_.journals->HasEnded(session)) {
    return SessionHasEnded(services_.journals->Read(session, 0));
  }
  if (const auto problem =
          services_.sharing->Check(caller, session, SessionUse::kSee)) {
    return DescribeSharingError(*problem,
                                services_.sharing->Blindfold(session));
  }
  return std::nullopt;
}

void LiveTabs::Subscribe(const LiveClient& client,
                         const Json& parameters,
                         CommandDone done) {
  const auto read = ReadPictureOptions(parameters, client.local);
  if (const auto* const error = std::get_if<CommandError>(&read)) {
    return done(FailedWith(*error));
  }
  PictureOptions options = std::get<PictureOptions>(read);
  options.tells_document = client.caller.kind == CallerKind::kPerson;
  const std::string session = services_.manager->SessionOf(options.tab);
  if (const auto refusal = Refuse(client.caller, session)) {
    return done(*refusal);
  }
  // Already now, so that Forget() works.
  clients_[client.caller.label].self = client;
  services_.manager->GetFeed(
      options.tab, [weak = weak_from_this(), client, session, options,
                    done = std::move(done)](std::shared_ptr<TabFeed> feed) {
        if (const auto live = weak.lock()) {
          live->Watch(client, session, options, feed, done);
        }
      });
}

void LiveTabs::Watch(const LiveClient& client,
                     const std::string& session,
                     const PictureOptions& options,
                     const std::shared_ptr<TabFeed>& feed,
                     const CommandDone& done) {
  Client* const known = Find(client.caller.label);
  if (!known) {
    return;  // It has left meanwhile.
  }
  if (!feed) {
    return done(TabNotOpen());
  }
  const uint64_t id = ++last_subscription_;
  const auto stream = std::make_shared<PictureStream>(
      services_.core, background_, feed, options, client.local, id,
      HostFor(client, session, options.tab, id));
  Subscription& subscription = known->subscriptions[id];
  subscription.tab = options.tab;
  subscription.session = session;
  subscription.stream = stream;
  subscription.watch = t1000::Watch::Start(services_.manager, session);
  done(Succeeded(
      {{"subscription", id}, {"format", PictureFormatName(options.format)}}));
  stream->Start();
}

PictureStream::Host LiveTabs::HostFor(const LiveClient& client,
                                      const std::string& session,
                                      const std::string& tab,
                                      uint64_t id) {
  const std::string label = client.caller.label;
  PictureStream::Host host;
  host.send = client.send;
  host.period = [this, caller = client.caller,
                 session]() -> std::optional<uint64_t> {
    if (caller.kind == CallerKind::kPerson) {
      return 0;  // People see all the time.
    }
    return services_.sharing->Check(caller, session, SessionUse::kSee)
               ? std::nullopt
               : std::optional(services_.sharing->Period(session));
  };
  host.ask = [this, caller = client.caller, session,
              tab](const FeedPicture& picture) {
    return services_.shown->Ask(caller, session, tab, picture);
  };
  host.has_room = [this, label] {
    const Client* const holder = Find(label);
    return holder && HasRoom(*holder);
  };
  host.sent = [this, label, id, local = client.local](
                  uint64_t number, const SentPicture& picture) {
    Client* const holder = Find(label);
    if (!holder) {
      return;
    }
    if (local) {
      holder->lent.emplace(id, number);
    }
    Subscription& subscription = holder->subscriptions.at(id);
    subscription.last_picture = number;
    auto& pictures = subscription.pictures;
    if (pictures.empty() || pictures.back().second != picture) {
      pictures.emplace_back(number, picture);
    }
  };
  host.dropped = [this] { ContinueAllSoon(); };
  host.ended = [this, label, id] {
    if (Client* const holder = Find(label)) {
      EndSubscription(*holder, id);
    }
  };
  return host;
}

void LiveTabs::SubscribeToSound(const LiveClient& client,
                                const Json& parameters,
                                CommandDone done) {
  const auto read = ReadSoundTab(parameters);
  if (const auto* const error = std::get_if<CommandError>(&read)) {
    return done(FailedWith(*error));
  }
  const std::string& tab = std::get<std::string>(read);
  const std::string session = services_.manager->SessionOf(tab);
  if (const auto refusal = Refuse(client.caller, session)) {
    return done(*refusal);
  }
  clients_[client.caller.label].self = client;  // As in Subscribe().
  services_.manager->GetFeed(
      tab, [weak = weak_from_this(), client, session, tab,
            done = std::move(done)](const std::shared_ptr<TabFeed>& feed) {
        if (const auto live = weak.lock()) {
          live->Listen(client, session, tab, feed, done);
        }
      });
}

void LiveTabs::Listen(const LiveClient& client,
                      const std::string& session,
                      const std::string& tab,
                      const std::shared_ptr<TabFeed>& feed,
                      const CommandDone& done) {
  Client* const known = Find(client.caller.label);
  if (!known) {
    return;  // It has left meanwhile.
  }
  if (!feed) {
    return done(TabNotOpen());
  }
  const uint64_t id = ++last_subscription_;
  SoundStream::Host host;
  host.send = client.send;
  host.may_hear =
      [this, caller = client.caller, session,
       clock = std::make_shared<ClockRequest>(services_.core, services_.manager,
                                              tab)](const SoundInfo& sound) {
        if (caller.kind == CallerKind::kPerson) {
          return true;
        }
        if (services_.sharing->Check(caller, session, SessionUse::kSee)) {
          return false;
        }
        if (services_.shown->IsAfterBlindfolds(session, sound)) {
          return true;
        }
        clock->Ask();  // Without it nobody can tell, and it would never end.
        return false;
      };
  host.ended = [this, label = client.caller.label, id] {
    if (Client* const holder = Find(label)) {
      holder->sounds.erase(id);
    }
  };
  SoundSubscription& subscription = known->sounds[id];
  subscription.stream = std::make_shared<SoundStream>(
      services_.core, feed, client.local, id, std::move(host));
  subscription.watch = t1000::Watch::Start(services_.manager, session);
  // First, or whoever plays something at the answer is not heard. It comes in
  // later tasks, so behind the answer.
  subscription.stream->Start();
  done(Succeeded({{"subscription", id}}));
  services_.manager->StartSound(tab);
}

CommandResult LiveTabs::HandlePictures(Client& client,
                                       const std::string& method,
                                       const Json& parameters) {
  const uint64_t id = NumberIn(parameters, "subscription");
  if (method == kRelease) {
    // Also of a subscription that is over.
    if (client.lent.erase({id, NumberIn(parameters, "picture")}) > 0) {
      ContinueAll();
    }
    return Succeeded(Json::object());
  }
  const auto found = client.subscriptions.find(id);
  if (found == client.subscriptions.end()) {
    return UnknownSubscription();
  }
  // The tab may turn out to be gone, and the subscription with it.
  const std::shared_ptr<PictureStream> stream = found->second.stream;
  if (method == kNext) {
    stream->AskForNext();
  } else if (method == kChange) {
    const auto limits = ReadPictureLimits(parameters);
    if (const auto* const error = std::get_if<CommandError>(&limits)) {
      return FailedWith(*error);
    }
    stream->SetLimits(std::get<PictureLimits>(limits));
  } else {
    EndSubscription(client, id);
  }
  return Succeeded(Json::object());
}

void LiveTabs::HandleInput(Client& client,
                           const std::string& method,
                           const Json& parameters,
                           CommandDone done) {
  const uint64_t id = NumberIn(parameters, "subscription");
  const auto found = client.subscriptions.find(id);
  if (found == client.subscriptions.end()) {
    return RefuseInput(client.self, method, parameters, done);
  }
  const Subscription& subscription = found->second;
  // The page that the person saw, if the input has a place on it.
  std::optional<uint64_t> document;
  auto read = ReadLiveInput(
      method, parameters, [&](uint64_t number) -> std::optional<PictureSize> {
        const auto picture = FindPicture(subscription, number);
        if (!picture) {
          return std::nullopt;
        }
        document = picture->document;
        return picture->size;
      });
  if (const auto* const error = std::get_if<CommandError>(&read)) {
    if (done) {
      done(FailedWith(*error));
    }
    return;
  }
  auto& input = client.inputs[subscription.session];
  if (!input) {
    input = std::make_shared<LiveInput>(services_, client.self.caller,
                                        subscription.session, client.self.send);
  }
  input->Add(id, subscription.tab, std::get<LiveAction>(std::move(read)),
             std::move(done), document);
}

void LiveTabs::EndSubscription(Client& client, uint64_t id) {
  const auto found = client.subscriptions.find(id);
  if (found == client.subscriptions.end()) {
    return;
  }
  const auto input = client.inputs.find(found->second.session);
  if (found->second.stream->IsMaking()) {
    ContinueAllSoon();
  }
  client.subscriptions.erase(found);
  if (input != client.inputs.end()) {
    input->second->LetGoInOrder();
  }
}

std::string LiveTabs::SessionIn(const Json& parameters) const {
  if (parameters.is_object()) {
    for (const char* name : {"tab", "popup", "session"}) {
      const auto found = parameters.find(name);
      if (found != parameters.end() && found->is_string()) {
        return services_.manager->SessionOf(*found);
      }
    }
  }
  return "";
}

void LiveTabs::FlushNotes() {
  for (const auto& [label, client] : clients_) {
    for (const auto& [session, input] : client.inputs) {
      input->FlushNotes();
    }
  }
}

bool LiveTabs::HasRoom(const Client& client) {
  if (!client.self.local) {
    return true;  // Nothing is lent.
  }
  const size_t being_made = std::count_if(
      client.subscriptions.begin(), client.subscriptions.end(),
      [](const auto& entry) { return entry.second.stream->IsMaking(); });
  return client.lent.size() + being_made < kMaxLent;
}

void LiveTabs::ClipboardRead(const std::string& session,
                             const std::string& tab) {
  std::vector<std::shared_ptr<LiveInput>> inputs;
  for (const auto& [label, client] : clients_) {
    const auto found = client.inputs.find(session);
    if (found != client.inputs.end()) {
      inputs.push_back(found->second);
    }
  }
  for (const auto& input : inputs) {
    input->ClipboardRead(tab);
  }
}

void LiveTabs::ContinueAllSoon() {
  // Not now, as this may come from one of the streams.
  services_.core->Post([weak = weak_from_this()] {
    if (const auto live = weak.lock()) {
      live->ContinueAll();
    }
  });
}

void LiveTabs::ContinueAll() {
  std::vector<std::shared_ptr<PictureStream>> streams;
  for (const auto& [label, client] : clients_) {
    for (const auto& [id, subscription] : client.subscriptions) {
      streams.push_back(subscription.stream);
    }
  }
  for (const auto& stream : streams) {
    stream->Continue();
  }
}

}  // namespace t1000
