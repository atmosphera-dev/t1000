// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/plugin.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <utility>

#include "plugins/loader.h"
#include "plugins/text.h"

namespace t1000 {
namespace {

Plugin& FromHandle(t1000_host* host) {
  return *reinterpret_cast<Plugin*>(host);
}

// noexcept: an exception must not get into the plugin's code.
const t1000_host_api kHostFunctions = {
    sizeof(t1000_host_api),
    T1000_INTERFACE_VERSION,
    [](t1000_host* host, int32_t level, t1000_string message) noexcept {
      FromHandle(host).Log(level, ToView(message));
    },
    [](t1000_host* host, t1000_string message) noexcept {
      FromHandle(host).SetError(ToView(message));
    },
    [](t1000_host* host, t1000_string id) noexcept {
      return FromHandle(host).GetApi(ToView(id));
    },
    [](t1000_host* host, t1000_string prefix) noexcept {
      return FromHandle(host).Subscribe(ToView(prefix));
    },
    [](t1000_host* host,
       t1000_string name,
       t1000_string description,
       t1000_string schema,
       int32_t audience,
       int32_t page_use) noexcept {
      return FromHandle(host).RegisterCommand(ToView(name), ToView(description),
                                              ToView(schema), audience,
                                              page_use);
    },
    [](t1000_host* host,
       t1000_string command,
       t1000_string parameters,
       const t1000_caller* caller,
       t1000_completion done,
       void* user_data,
       uint64_t* number) noexcept {
      return FromHandle(host).Call(ToView(command), ToView(parameters), caller,
                                   done, user_data, number);
    },
    [](t1000_host* host, uint64_t number) noexcept {
      return FromHandle(host).Cancel(number);
    },
    [](t1000_host* host,
       uint64_t call,
       int32_t outcome,
       t1000_string json) noexcept {
      return FromHandle(host).Reply(call, outcome, ToView(json));
    },
};

// A picture as a plugin gets it, with what keeps its pixels.
struct GivenPicture {
  t1000_picture
      picture;  // The first member, so that its address is this one's.
  FeedPicture kept;
};

t1000_pixels PixelsOf(const Picture& picture) {
  const PictureInfo& info = picture.info();
  return {picture.pixels(), info.stride, info.width, info.height};
}

// Null if its pixels are lost.
const t1000_picture* MakePicture(TimedPicture taken) {
  auto given = std::make_unique<GivenPicture>();
  given->kept = std::move(taken.picture);
  const FeedPicture& kept = given->kept;
  const double scale = kept.page->info().scale;
  given->picture = {taken.time_us, PixelsOf(*kept.page), scale, {}, 0, 0};
  if (!given->picture.page.data) {
    return nullptr;
  }
  if (kept.drop_down) {
    const ViewRect& bounds = kept.drop_down_bounds;
    given->picture.list = PixelsOf(*kept.drop_down);
    if (!given->picture.list.data) {
      return nullptr;
    }
    given->picture.list_x = static_cast<int32_t>(std::lround(bounds.x * scale));
    given->picture.list_y = static_cast<int32_t>(std::lround(bounds.y * scale));
  }
  return &given.release()->picture;
}

const t1000_pictures_api kPictureFunctions = {
    sizeof(t1000_pictures_api),
    0,
    [](t1000_host* host,
       t1000_string tab,
       t1000_on_picture on_notice,
       void* user_data,
       uint64_t* follower) noexcept {
      return FromHandle(host).Follow(ToView(tab), on_notice, user_data,
                                     follower);
    },
    [](t1000_host* host, uint64_t follower) noexcept {
      FromHandle(host).Unfollow(follower);
    },
    [](t1000_host* host, uint64_t follower) noexcept {
      return FromHandle(host).TakePicture(follower);
    },
    [](t1000_host*, const t1000_picture* picture) noexcept {
      delete reinterpret_cast<const GivenPicture*>(picture);
    },
};

const t1000_sound_api kSoundFunctions = {
    sizeof(t1000_sound_api),
    0,
    [](t1000_host* host,
       t1000_string tab,
       t1000_on_sound on_sound,
       void* user_data,
       uint64_t* listener) noexcept {
      return FromHandle(host).Listen(ToView(tab), on_sound, user_data,
                                     listener);
    },
    [](t1000_host* host, uint64_t listener) noexcept {
      FromHandle(host).Unlisten(listener);
    },
};

const t1000_page_log_api kPageLogFunctions = {
    sizeof(t1000_page_log_api),
    0,
    [](t1000_host* host,
       t1000_string tab,
       t1000_on_page_log on_log,
       void* user_data,
       uint64_t* follower) noexcept {
      return FromHandle(host).FollowLog(ToView(tab), on_log, user_data,
                                        follower);
    },
    [](t1000_host* host, uint64_t follower) noexcept {
      FromHandle(host).UnfollowLog(follower);
    },
};

// About a second of sound.
constexpr size_t kMaxWaitingSounds = 100;

int32_t CodeOf(PictureNotice::Kind kind) {
  switch (kind) {
    case PictureNotice::Kind::kPicture:
      return T1000_PICTURE_NEW;
    case PictureNotice::Kind::kResized:
      return T1000_PICTURE_RESIZED;
    case PictureNotice::Kind::kHidden:
      return T1000_PICTURE_HIDDEN;
    case PictureNotice::Kind::kShown:
      return T1000_PICTURE_SHOWN;
    case PictureNotice::Kind::kEnded:
      return T1000_PICTURE_ENDED;
  }
  return T1000_PICTURE_ENDED;
}

std::string Quote(std::string_view text) {
  return ToText(Json(std::string(text)));
}

// Fills |error| from a JSON object as described at T1000_ERROR.
bool ReadError(const Json& json, CommandError& error) {
  for (const auto& [key, value] : json.items()) {
    if (key != "code" && key != "message" && key != "details" &&
        key != "events") {
      return false;
    }
  }
  const Json code = json.value("code", Json());
  const Json message = json.value("message", Json());
  // They are in an error that the plugin got from a call and passes on.
  const Json events = json.value("events", Json());
  if (!code.is_string() || !IsWord(code.get<std::string>()) ||
      !message.is_string() || message == "" ||
      !(events.is_null() || events.is_array())) {
    return false;
  }
  error = {code, message, json.value("details", Json())};
  error.events = events;
  return true;
}

}  // namespace

std::optional<CommandResult> ReadAnswer(int32_t outcome,
                                        std::string_view json,
                                        std::string& problem) {
  if (outcome != T1000_RESULT && outcome != T1000_ERROR) {
    problem = "the outcome is neither T1000_RESULT nor T1000_ERROR";
    return std::nullopt;
  }
  auto value = ParseJson(json);
  if (!value || !value->is_object()) {
    problem = "the answer is not a JSON object";
    return std::nullopt;
  }
  CommandResult result;
  if (outcome == T1000_RESULT) {
    result.value = std::move(*value);
  } else if (!ReadError(*value, result.error.emplace())) {
    problem =
        "the error is not {\"code\": WORD, \"message\": TEXT}, with "
        "\"details\" if needed";
    return std::nullopt;
  }
  return result;
}

std::optional<Caller> ReadCaller(const t1000_caller& caller,
                                 std::string& problem) {
  if (ToView(caller.label).empty()) {
    problem = "the caller has no label";
    return std::nullopt;
  }
  if (caller.kind != T1000_AGENT && caller.kind != T1000_PERSON) {
    problem = "the caller is neither T1000_AGENT nor T1000_PERSON";
    return std::nullopt;
  }
  return Caller{ToString(caller.label), caller.kind == T1000_PERSON
                                            ? CallerKind::kPerson
                                            : CallerKind::kAgent};
}

std::optional<Audience> ReadAudience(int32_t audience) {
  switch (audience) {
    case T1000_FOR_AGENTS:
      return Audience::kAgent;
    case T1000_FOR_PEOPLE:
      return Audience::kPerson;
    case T1000_FOR_PLUGINS:
      return Audience::kInternal;
  }
  return std::nullopt;
}

std::optional<PageUse> ReadPageUse(int32_t page_use) {
  switch (page_use) {
    case T1000_PAGE_NONE:
      return PageUse::kNone;
    case T1000_PAGE_SEE:
      return PageUse::kSee;
    case T1000_PAGE_ACT:
      return PageUse::kAct;
  }
  return std::nullopt;
}

std::string LogLine(const std::string& id,
                    int32_t level,
                    std::string_view message) {
  std::string line = "[" + id + "] ";
  if (level == T1000_LOG_ERROR) {
    line += "error: ";
  } else if (level == T1000_LOG_WARNING) {
    line += "warning: ";
  }
  return line.append(message);
}

bool IsNeverDropped(std::string_view event) {
  return event == "session.ended" || event == "tab.ended" ||
         event == "blindfold.on" || event == "blindfold.off";
}

Plugin::Plugin(const t1000_entry& entry,
               std::string config,
               std::shared_ptr<CommandRegistry> registry,
               LogSink log,
               std::shared_ptr<PictureSource> pictures)
    : entry_(entry),
      id_(ToString(entry.id)),
      config_(std::move(config)),
      log_(std::move(log)),
      has_pictures_(!!pictures),
      registry_(std::move(registry)),
      pictures_(std::move(pictures)) {}

std::optional<std::string> Plugin::Start() {
  std::promise<std::optional<std::string>> started;
  auto problem = started.get_future();
  thread_ = std::thread([this, &started] {
    auto failure = CreateAndStart();
    const bool failed = failure.has_value();
    started.set_value(std::move(failure));  // |started| is gone after this.
    if (!failed) {
      DeliverAll();
    }
  });
  auto result = problem.get();
  if (result) {
    thread_.join();
    queue_->Close();
    SetState(State::kStopped);
  }
  return result;
}

void Plugin::RefuseCalls() {
  SetState(State::kStopping);
}

void Plugin::Join() {
  thread_.join();
}

void Plugin::DeliverEvent(const Event& event) {
  {
    std::lock_guard lock(mutex_);
    if (std::none_of(prefixes_.begin(), prefixes_.end(),
                     [&event](const std::string& prefix) {
                       return event.name.starts_with(prefix);
                     })) {
      return;
    }
  }
  Json data = event.data;
  data["time_us"] = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count();
  EventText text{event.name, ToText(data)};
  if (IsNeverDropped(event.name)) {
    // As a task, because the queue keeps all of those.
    queue_->PostTask([this, text = std::move(text)] { DeliverText(text); });
  } else {
    queue_->PostEvent(std::move(text));
  }
}

void Plugin::BeginStop() {
  std::map<uint64_t, std::shared_ptr<PictureFollower>> followers;
  std::map<uint64_t, std::shared_ptr<SoundListener>> listeners;
  std::map<uint64_t, std::shared_ptr<LogFollower>> log_followers;
  {
    std::lock_guard lock(mutex_);
    followers = followers_;
    listeners = listeners_;
    log_followers = log_followers_;
  }
  for (const auto& [id, follower] : followers) {
    follower->End();
  }
  for (const auto& [id, listener] : listeners) {
    listener->End();
  }
  for (const auto& [id, follower] : log_followers) {
    follower->End();
  }
  queue_->PostTask([this] { StopPlugin(); });
  queue_->Close();
}

void Plugin::Log(int32_t level, std::string_view message) {
  log_(LogLine(id_, level, message));
}

void Plugin::SetError(std::string_view message) {
  std::lock_guard lock(mutex_);
  error_ = message;
}

t1000_status Plugin::Subscribe(std::string_view prefix) {
  std::unique_lock lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  if (!functions_->on_event) {
    lock.unlock();
    return Refuse("subscribe()", "the plugin has no on_event()");
  }
  prefixes_.emplace_back(prefix);
  return T1000_OK;
}

t1000_status Plugin::RegisterCommand(std::string_view name,
                                     std::string_view description,
                                     std::string_view schema,
                                     int32_t audience,
                                     int32_t page_use) {
  const std::string function = "register_command() for " + Quote(name);
  auto parsed = ParseJson(schema);
  if (!parsed) {
    return Refuse(function, "the schema is not JSON");
  }
  if (!name.starts_with(id_ + ".")) {
    return Refuse(function, "the name must start with \"" + id_ + ".\"");
  }
  const auto readers = ReadAudience(audience);
  if (!readers) {
    return Refuse(function, "the audience is not one of T1000_FOR_*");
  }
  const auto use = ReadPageUse(page_use);
  if (!use) {
    return Refuse(function, "the page use is not one of T1000_PAGE_*");
  }
  std::unique_lock lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  if (!functions_->on_command) {
    lock.unlock();
    return Refuse(function, "the plugin has no on_command()");
  }
  const auto error = registry_->Register(
      {std::string(name), std::string(description), std::move(*parsed),
       [this](const CommandCall& call, CommandDone reply) {
         DeliverCommand(call, std::move(reply));
       },
       *readers, *use});
  lock.unlock();
  if (!error) {
    return T1000_OK;
  }
  Refuse(function, error->message);
  return error->problem == RegisterProblem::kExists ? T1000_E_EXISTS
                                                    : T1000_E_INVALID;
}

t1000_status Plugin::Call(std::string_view command,
                          std::string_view parameters,
                          const t1000_caller* caller,
                          t1000_completion done,
                          void* user_data,
                          uint64_t* number) {
  const std::string function = "call() of " + Quote(command);
  if (!done) {
    return Refuse(function, "there is no completion function");
  }
  auto parsed = ParseJson(parameters);
  if (!parsed) {
    return Refuse(function, "the parameters are not JSON");
  }
  std::optional<Caller> who;
  if (caller) {
    std::string problem;
    who = ReadCaller(*caller, problem);
    if (!who) {
      return Refuse(function, problem);
    }
  }
  // Locked until the registry has the call, so that RefuseCalls() leaves none
  // behind.
  std::lock_guard lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  const uint64_t call = registry_->Call(
      id_, who, std::string(command), std::move(*parsed),
      [queue = queue_, done, user_data](const CommandResult& result) {
        queue->PostTask([done, user_data, failed = result.error.has_value(),
                         json = ToText(result.error ? ErrorJson(*result.error)
                                                    : result.value)] {
          done(user_data, failed ? T1000_ERROR : T1000_RESULT, Borrow(json));
        });
      });
  if (number) {
    *number = call;
  }
  return T1000_OK;
}

t1000_status Plugin::Cancel(uint64_t number) {
  std::lock_guard lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  registry_->Cancel(id_, number);
  return T1000_OK;
}

t1000_status Plugin::Reply(uint64_t call,
                           int32_t outcome,
                           std::string_view json) {
  std::string problem;
  const auto result = ReadAnswer(outcome, json, problem);
  CommandDone reply;
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::kStarting || state_ == State::kStopped) {
      return T1000_E_NOT_RUNNING;
    }
    const auto found = unanswered_.find(call);
    if (found == unanswered_.end()) {
      return T1000_E_NO_CALL;
    }
    if (result) {
      reply = std::move(found->second);
      unanswered_.erase(found);
    }
  }
  if (!result) {
    return Refuse("reply()", problem);
  }
  reply(*result);
  return T1000_OK;
}

const void* Plugin::GetApi(std::string_view id) const {
  if (has_pictures_ && id == T1000_PICTURES) {
    return &kPictureFunctions;
  }
  if (has_pictures_ && id == T1000_PAGE_LOG) {
    return &kPageLogFunctions;
  }
  return has_pictures_ && id == T1000_SOUND ? &kSoundFunctions : nullptr;
}

t1000_status Plugin::Follow(std::string_view tab,
                            t1000_on_picture on_notice,
                            void* user_data,
                            uint64_t* follower) {
  if (!on_notice || !follower) {
    return Refuse("follow()", "on_notice or follower is NULL");
  }
  std::shared_ptr<PictureFollower> added;
  {
    std::lock_guard lock(mutex_);
    if (state_ != State::kRunning) {
      return T1000_E_NOT_RUNNING;
    }
    const uint64_t id = ++last_follower_;
    added = std::make_shared<PictureFollower>(
        pictures_, std::string(tab),
        [to = Delivery{queue_, this}, id, on_notice,
         user_data](const PictureNotice& notice) {
          DeliverNotice(to, id, on_notice, user_data, notice);
        });
    followers_[id] = added;
    *follower = id;
    // Locked until this is posted, so that BeginStop() comes after it.
    pictures_->core().Post([added] { added->Start(); });
  }
  return T1000_OK;
}

void Plugin::Unfollow(uint64_t follower) {
  std::lock_guard lock(mutex_);
  const auto found = followers_.find(follower);
  if (found != followers_.end()) {
    pictures_->core().Post([ending = found->second] { ending->End(); });
  }
}

const t1000_picture* Plugin::TakePicture(uint64_t follower) {
  std::shared_ptr<PictureFollower> taker;
  {
    std::lock_guard lock(mutex_);
    const auto found = followers_.find(follower);
    if (found == followers_.end()) {
      return nullptr;
    }
    taker = found->second;
  }
  auto taken = taker->Take();
  return taken ? MakePicture(std::move(*taken)) : nullptr;
}

void Plugin::DeliverNotice(const Delivery& to,
                           uint64_t follower,
                           t1000_on_picture on_notice,
                           void* user_data,
                           const PictureNotice& notice) {
  to.queue->PostTask([plugin = to.plugin, follower, on_notice, user_data,
                      notice] {
    const t1000_picture_notice told = {CodeOf(notice.kind), 0, notice.time_us,
                                       notice.width, notice.height};
    on_notice(user_data, &told);
    if (notice.kind == PictureNotice::Kind::kEnded) {
      std::lock_guard lock(plugin->mutex_);
      plugin->followers_.erase(follower);
    }
  });
}

t1000_status Plugin::Listen(std::string_view tab,
                            t1000_on_sound on_sound,
                            void* user_data,
                            uint64_t* listener) {
  if (!on_sound || !listener) {
    return Refuse("listen()", "on_sound or listener is NULL");
  }
  std::shared_ptr<SoundListener> added;
  {
    std::lock_guard lock(mutex_);
    if (state_ != State::kRunning) {
      return T1000_E_NOT_RUNNING;
    }
    const uint64_t id = ++last_follower_;
    added = std::make_shared<SoundListener>(
        pictures_, std::string(tab),
        [to = Delivery{queue_, this}, id, on_sound, user_data,
         waiting = std::make_shared<std::atomic<size_t>>(0)](
            const TimedSound& sound) {
          DeliverSound(to, id, on_sound, user_data, waiting, sound);
        });
    listeners_[id] = added;
    *listener = id;
    // As in Follow().
    pictures_->core().Post([added] { added->Start(); });
  }
  return T1000_OK;
}

void Plugin::Unlisten(uint64_t listener) {
  std::lock_guard lock(mutex_);
  const auto found = listeners_.find(listener);
  if (found != listeners_.end()) {
    pictures_->core().Post([ending = found->second] { ending->End(); });
  }
}

void Plugin::DeliverSound(const Delivery& to,
                          uint64_t listener,
                          t1000_on_sound on_sound,
                          void* user_data,
                          const std::shared_ptr<std::atomic<size_t>>& waiting,
                          const TimedSound& sound) {
  if (!sound.sound) {
    to.queue->PostTask([plugin = to.plugin, listener, on_sound, user_data] {
      on_sound(user_data, nullptr);
      std::lock_guard lock(plugin->mutex_);
      plugin->listeners_.erase(listener);
    });
  } else if (*waiting < kMaxWaitingSounds) {
    ++*waiting;
    to.queue->PostTask([on_sound, user_data, waiting, sound] {
      --*waiting;
      const SoundInfo& info = sound.sound->info;
      const t1000_sound given = {sound.time_us, sound.sound->samples.data(),
                                 info.rate,     info.channels,
                                 info.frames,   0};
      on_sound(user_data, &given);
    });
  }
}

t1000_status Plugin::FollowLog(std::string_view tab,
                               t1000_on_page_log on_log,
                               void* user_data,
                               uint64_t* follower) {
  if (!on_log || !follower) {
    return Refuse("follow()", "on_log or follower is NULL");
  }
  std::lock_guard lock(mutex_);
  if (state_ != State::kRunning) {
    return T1000_E_NOT_RUNNING;
  }
  const uint64_t id = ++last_follower_;
  const auto added = std::make_shared<LogFollower>(
      pictures_->services(), std::string(tab),
      [to = Delivery{queue_, this}, id, on_log,
       user_data](const std::optional<Json>& log) {
        DeliverLog(to, id, on_log, user_data, log);
      });
  log_followers_[id] = added;
  *follower = id;
  // As in Follow().
  pictures_->core().Post([added] { added->Start(); });
  return T1000_OK;
}

void Plugin::UnfollowLog(uint64_t follower) {
  std::lock_guard lock(mutex_);
  const auto found = log_followers_.find(follower);
  if (found != log_followers_.end()) {
    pictures_->core().Post([ending = found->second] { ending->End(); });
  }
}

void Plugin::DeliverLog(const Delivery& to,
                        uint64_t follower,
                        t1000_on_page_log on_log,
                        void* user_data,
                        const std::optional<Json>& log) {
  to.queue->PostTask([plugin = to.plugin, follower, on_log, user_data,
                      is_last = !log, text = log ? ToText(*log) : ""] {
    on_log(user_data, is_last ? t1000_string{nullptr, 0} : Borrow(text));
    std::lock_guard lock(plugin->mutex_);
    const auto found = plugin->log_followers_.find(follower);
    if (found == plugin->log_followers_.end()) {
      return;
    }
    if (is_last) {
      plugin->log_followers_.erase(found);
    } else {
      plugin->pictures_->core().Post(
          [taker = found->second] { taker->Taken(); });
    }
  });
}

std::optional<std::string> Plugin::CreateAndStart() {
  const t1000_plugin_api* functions = nullptr;
  t1000_status status =
      entry_.create(reinterpret_cast<t1000_host*>(this), &kHostFunctions,
                    Borrow(config_), &functions, &self_);
  if (status != T1000_OK) {
    return TakeError("create()", status);
  }
  if (auto problem = FindFunctionsProblem(functions)) {
    return problem;
  }
  functions_ = functions;
  SetState(State::kRunning);
  status = functions_->start(self_);
  return status == T1000_OK ? std::nullopt
                            : std::optional(TakeError("start()", status));
}

std::string Plugin::TakeError(const char* function, t1000_status status) {
  std::lock_guard lock(mutex_);
  return std::string(function) + " failed" +
         (error_.empty()
              ? " with status " + std::to_string(status) + " and gave no reason"
              : ": " + error_);
}

void Plugin::DeliverAll() {
  while (auto item = queue_->Take()) {
    if (const auto* const task = std::get_if<DeliveryQueue::Task>(&*item)) {
      (*task)();
    } else {
      DeliverText(std::get<EventText>(*item));
    }
  }
}

void Plugin::DeliverText(const EventText& event) {
  functions_->on_event(self_, Borrow(event.name), Borrow(event.json));
}

void Plugin::StopPlugin() {
  functions_->stop(self_);
  SetState(State::kStopped);
}

void Plugin::DeliverCommand(const CommandCall& call, CommandDone reply) {
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::kStopped) {
      return;  // The registry ends the call.
    }
    unanswered_[call.id] = std::move(reply);
  }
  queue_->PostTask([this, id = call.id, command = call.command,
                    parameters = ToText(call.parameters),
                    caller = call.caller] {
    const t1000_caller who = Borrow(caller);
    functions_->on_command(self_, id, Borrow(command), Borrow(parameters),
                           &who);
  });
}

t1000_status Plugin::Refuse(const std::string& function,
                            const std::string& reason) {
  Log(T1000_LOG_WARNING, function + " refused: " + reason);
  return T1000_E_INVALID;
}

void Plugin::SetState(State state) {
  std::map<uint64_t, CommandDone> dropped;  // Destroyed without the lock.
  std::shared_ptr<CommandRegistry> registry;
  std::shared_ptr<PictureSource> pictures;
  std::map<uint64_t, std::shared_ptr<PictureFollower>> followers;
  std::map<uint64_t, std::shared_ptr<SoundListener>> listeners;
  std::map<uint64_t, std::shared_ptr<LogFollower>> log_followers;
  std::lock_guard lock(mutex_);
  state_ = state;
  if (state == State::kStopped) {
    dropped.swap(unanswered_);
    registry.swap(registry_);
    pictures.swap(pictures_);
    followers.swap(followers_);
    listeners.swap(listeners_);
    log_followers.swap(log_followers_);
    // There are some left if start() has failed. After their own start, which
    // is waiting there or done.
    for (const auto& [id, follower] : followers) {
      pictures->core().Post([ending = follower] { ending->End(); });
    }
    for (const auto& [id, listener] : listeners) {
      pictures->core().Post([ending = listener] { ending->End(); });
    }
    for (const auto& [id, follower] : log_followers) {
      pictures->core().Post([ending = follower] { ending->End(); });
    }
  }
}

}  // namespace t1000
