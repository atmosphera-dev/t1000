// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The plugin that records sessions. docs/RECORDING.md tells what it does.
//
// Everything arrives on the delivery thread. What takes long, like reading a
// recording or waiting for its end, is done on the worker's thread.
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "answers.h"
#include "session_recording.h"
#include "store.h"
#include "t1000/page_log.hpp"
#include "t1000/pictures.hpp"
#include "t1000/plugin.hpp"
#include "t1000/sound.hpp"
#include "worker.h"

namespace t1000::recorder {
namespace {

using plugin::Host;
using plugin::PageLogs;
using plugin::Pictures;
using plugin::Sounds;

std::string FolderFrom(std::string_view config) {
  const Json json = Json::parse(config);
  for (const auto& [key, value] : json.items()) {
    if (key != "folder" || !value.is_string()) {
      throw std::runtime_error(
          "the only setting is \"folder\", the place for recordings");
    }
  }
  return json.contains("folder")
             ? json["folder"].get<std::string>()
             : FindDefaultFolder(std::getenv("XDG_DATA_HOME"),
                                 std::getenv("HOME"));
}

std::string TextOf(const Json& object, const char* key) {
  const auto member = object.is_object() ? object.find(key) : object.end();
  return member != object.end() && member->is_string()
             ? member->get<std::string>()
             : "";
}

bool FlagOf(const Json& object, const char* key, bool otherwise) {
  const auto member = object.find(key);
  return member != object.end() && member->is_boolean() ? member->get<bool>()
                                                        : otherwise;
}

Json Property(const char* type, const char* description) {
  return {{"type", type}, {"description", description}};
}

Json Schema(Json properties, Json required) {
  return {{"type", "object"},
          {"properties", std::move(properties)},
          {"required", std::move(required)},
          {"additionalProperties", false}};
}

Json SessionProperty() {
  return Property("string", "The session, from session.open.");
}

Json RecordingProperty() {
  return Property("string", "The recording, from recording.start or .list.");
}

Json StepProperty(const char* description) {
  Json property = Property("integer", description);
  property["minimum"] = 1;
  return property;
}

// Viewers need these to show what there is. Steps and pictures say the same.
bool IsNewsForViewers(std::string_view event) {
  return event == "session.opened" || event == "tab.opened" ||
         event == "tab.address" || event == "tab.title";
}

// The picture as the recorder uses it. It keeps T1000's until it goes.
Picture Read(const std::shared_ptr<const t1000_picture>& given) {
  const auto part = [&given](const t1000_pixels& pixels) {
    return Picture{std::shared_ptr<const uint8_t>(given, pixels.data),
                   pixels.width, pixels.height,
                   static_cast<int>(pixels.stride)};
  };
  const Picture page = part(given->page);
  return given->list.data && IsUsable(page)
             ? DrawOver(page, part(given->list), given->list_x, given->list_y)
             : page;
}

// Nothing if the video cannot use it.
std::optional<Sound> Read(const t1000_sound& given) {
  if (given.rate != kSoundRate) {
    return std::nullopt;
  }
  const size_t count = static_cast<size_t>(given.channels) * given.frames;
  return Sound{given.channels, {given.samples, given.samples + count}};
}

class RecorderPlugin final : public plugin::Plugin {
 public:
  RecorderPlugin(Host host, std::string_view config)
      : host_(host),
        pictures_(Pictures::Of(host)),
        sounds_(Sounds::Of(host)),
        page_logs_(PageLogs::Of(host)),
        store_(FolderFrom(config)) {}

  void Start() override {
    if (!pictures_) {
      throw std::runtime_error("this T1000 gives plugins no pictures");
    }
    worker_.emplace([this] { return Tick(); });
    plugin::Require(host_.Subscribe(""), "subscribe");
    RegisterCommands();
  }

  void Stop() override {
    std::map<std::string, Active> active;
    {
      std::lock_guard lock(mutex_);
      active.swap(active_);
    }
    for (auto& [session, recording] : active) {
      const Stopping stopping =
          recording.stopping.value_or(Stopping{NowUs(), {}});
      End(std::move(recording), stopping.time_us, stopping.done);
    }
    worker_->Finish();  // Waits until all is written.
  }

  void OnEvent(std::string_view name, std::string_view json) override;
  void OnCommand(uint64_t call,
                 std::string_view command,
                 std::string_view parameters,
                 const t1000_caller& caller) override;

 private:
  using Answer = std::variant<Json, Refusal>;

  // Called on the worker's thread when all is written.
  using EndDone =
      std::function<void(const std::string& id, const Recording::Outcome&)>;
  struct Stopping {
    int64_t time_us = 0;
    EndDone done;
  };
  struct Active {
    std::unique_ptr<SessionRecording> recording;
    std::set<uint64_t> followers;
    std::set<uint64_t> listeners;
    std::set<uint64_t> log_followers;
    // Somebody has stopped it. It takes nothing new any more, but what the
    // pages have said before is still on its way.
    std::optional<Stopping> stopping;
  };

  // What is known of the tabs of a session, also while nobody records it.
  struct Tabs {
    std::string active;  // The one last acted in or opened, if it is open.
    std::set<std::string> ended;
  };

  void RegisterCommands();
  void Reply(uint64_t call, const Answer& answer) const {
    if (const auto* const json = std::get_if<Json>(&answer)) {
      host_.Reply(call, ToText(*json));
    } else {
      const Refusal& refusal = std::get<Refusal>(answer);
      host_.ReplyError(call, plugin::ErrorJson(refusal.code, refusal.message));
    }
  }

  // These need |mutex_|.
  void OnStarted(const Json& data);
  void OnFinished(const Json& data);
  void OnSessionEvent(std::string_view name, Json data);
  void Follow(const std::string& session, const std::string& tab);
  void Listen(const std::string& session, const std::string& tab);
  void OnNotice(const std::string& session,
                const std::string& tab,
                uint64_t follower,
                const t1000_picture_notice& notice);
  void FollowLog(const std::string& session, const std::string& tab);
  void OnLog(const std::string& session,
             const std::string& tab,
             uint64_t follower,
             std::optional<std::string_view> json);
  // Null also if it is stopping.
  Active* Find(const std::string& session) {
    const auto found = active_.find(session);
    return found == active_.end() || found->second.stopping ? nullptr
                                                            : &found->second;
  }

  // Not with |mutex_|, because they take it.
  void StartRecording(uint64_t call, const Json& parameters);
  Answer Begin(const Json& parameters, const Json& sessions);
  void StopRecording(uint64_t call, const std::string& session);
  std::optional<int64_t> Tick();

  void End(Active active, int64_t time_us, EndDone done);
  // Answers from the files.
  Answer Look(std::string_view command, const Json& parameters) const;
  Answer LookAt(const HistoryReader& history,
                std::string_view command,
                const Json& parameters) const;
  Answer CompareWith(const HistoryReader& history,
                     const Json& parameters) const;

  const Host host_;
  const std::optional<Pictures> pictures_;
  const std::optional<Sounds> sounds_;
  const std::optional<PageLogs> page_logs_;
  const Store store_;

  std::mutex mutex_;
  // Guarded by |mutex_|.
  std::map<std::string, Active> active_;  // By session.
  std::map<std::string, Tabs> tabs_;      // The same.

  std::optional<Worker> worker_;  // Last: its thread uses the rest.
};

void RecorderPlugin::RegisterCommands() {
  const auto add = [this](const char* name, const char* description,
                          const Json& schema, int32_t page_use) {
    plugin::Require(host_.RegisterCommand(name, description, schema.dump(),
                                          T1000_FOR_AGENTS, page_use),
                    name);
  };
  add("recording.start",
      "Records a session until recording.stop: a video with sound for people, "
      "and all steps with pictures for looking things up later. What pages "
      "show and "
      "what is typed is recorded as it is, except while there is a blindfold.",
      Schema({{"session", SessionProperty()},
              {"name", Property("string", "What this is about, for later.")},
              {"video", Property("boolean", "Without it: true.")},
              {"sound", Property("boolean",
                                 "What the page plays, in the video. Without "
                                 "it: true.")},
              {"steps", Property("boolean", "Without it: true.")},
              {"console", Property("boolean",
                                   "What pages say in their console, with the "
                                   "steps. Without it: true.")},
              {"network", Property("boolean",
                                   "What pages load, and what fails, with the "
                                   "steps. Without it: true.")}},
             {"session"}),
      T1000_PAGE_NONE);
  add("recording.stop",
      "Ends the recording of a session and returns once all is written. "
      "Closing "
      "the session does it as well.",
      Schema({{"session", SessionProperty()}}, {"session"}), T1000_PAGE_NONE);
  add("recording.list",
      "Lists all recordings, the newest first. They stay until "
      "recording.delete.",
      Schema(Json::object(), Json::array()), T1000_PAGE_NONE);
  add("recording.steps",
      "Lists the steps of a recording, also of one that is still running: what "
      "was called, with what, and what happened in between. The \"notes\" of a "
      "step say if pages had errors, failed requests or dialogs during it or "
      "after it, and \"not listened to\" if T1000 did not hear a tab then. "
      "recording.step tells more about one.",
      Schema({{"recording", RecordingProperty()},
              {"first", StepProperty("Start with this step. Without it: 1.")},
              {"last", StepProperty("Stop after this step.")},
              {"text", Property("string",
                                "Only steps with this in their parameters, "
                                "result, error or page.")},
              {"errors", Property("boolean", "Only steps that failed.")}},
             {"recording"}),
      T1000_PAGE_SEE);
  add("recording.step",
      "Returns one step with its whole result, and what pages said in their "
      "console, loaded and asked in dialogs until the next step.",
      Schema({{"recording", RecordingProperty()},
              {"step", StepProperty("The number of the step.")}},
             {"recording", "step"}),
      T1000_PAGE_SEE);
  Json when = Property("string", "Without it: after.");
  when["enum"] = {"before", "after"};
  add("recording.picture",
      "Returns what the tab showed before or after a step. Steps that only "
      "read "
      "have no pictures.",
      Schema({{"recording", RecordingProperty()},
              {"step", StepProperty("The number of the step.")},
              {"when", when}},
             {"recording", "step"}),
      T1000_PAGE_SEE);
  Json what = Property("string", "Only these. Without it: all.");
  what["enum"] = {"console", "request", "dialog"};
  Json from = Property("integer",
                       "Begin with this step: \"more_from\" of an earlier "
                       "answer. 0, or without it: from the start.");
  from["minimum"] = 0;
  add("recording.search",
      "Finds what pages said in their console, loaded and asked in dialogs, "
      "with the step to which it belongs. Step 0 is the time before the first "
      "one. For steps themselves use recording.steps with \"text\".",
      Schema({{"recording", RecordingProperty()},
              {"what", what},
              {"text", Property("string", "Only what has this in it.")},
              {"failed",
               Property("boolean", "Only errors, and requests that failed.")},
              {"first", from}},
             {"recording"}),
      T1000_PAGE_SEE);
  add("recording.compare",
      "Compares two steps, of one recording or of two: which lines of the "
      "result went (-) and came (+), whether the picture changed, and which "
      "errors, failed requests and dialogs are new. Without steps, two whole "
      "recordings: what is new in the second. If the first may lack something, "
      "it is in \"cannot_tell\" instead, and \"missing\" says why.",
      Schema({{"recording", RecordingProperty()},
              {"with", Property("string",
                                "Another recording, which \"second\" is of. "
                                "Without it: the same one.")},
              {"first", StepProperty("The number of the earlier step.")},
              {"second", StepProperty("The number of the later step.")}},
             {"recording"}),
      T1000_PAGE_SEE);
  add("recording.delete", "Deletes a recording with all of its files.",
      Schema({{"recording", RecordingProperty()}}, {"recording"}),
      T1000_PAGE_NONE);
}

void RecorderPlugin::OnEvent(std::string_view name, std::string_view json) {
  if (name == "tab.cursor") {
    return;
  }
  std::lock_guard lock(mutex_);
  if (name == "call.finished") {
    bool waiting = false;
    for (const auto& [session, active] : active_) {
      waiting |= !active.stopping && active.recording->HasOpenCalls();
    }
    // Results may be large, so nobody reads one for nothing.
    if (waiting) {
      OnFinished(Json::parse(json));
    }
  } else if (name == "call.started") {
    OnStarted(Json::parse(json));
  } else {
    OnSessionEvent(name, Json::parse(json));
  }
  // What has just come may have to be done at a certain time.
  worker_->Post({});
}

void RecorderPlugin::OnStarted(const Json& data) {
  const std::string session = TextOf(data, "session");
  const std::string command = TextOf(data, "command");
  if (session.empty() || data.contains("hidden") ||
      command.starts_with("recording.")) {
    return;
  }
  StartedCall call;
  call.id = data.at("call");
  call.time_us = data.at("time_us");
  call.caller = data.at("caller");
  call.command = command;
  call.params = data.at("parameters");
  call.tab = TextOf(call.params, "tab");
  call.acts = TextOf(data, "page_use") == "act";
  Tabs& tabs = tabs_[session];
  if (tabs.ended.contains(call.tab)) {
    // This will fail, and there is nothing to see.
    call.tab.clear();
  }
  if (call.acts && !call.tab.empty()) {
    tabs.active = call.tab;
  }
  if (Active* const active = Find(session)) {
    active->recording->StartCall(std::move(call));
  }
}

void RecorderPlugin::OnFinished(const Json& data) {
  const uint64_t id = data.at("call");
  const auto part = [&data](const char* name) {
    const auto found = data.find(name);
    return found == data.end() ? Json() : *found;
  };
  for (auto& [session, active] : active_) {
    if (!active.stopping && active.recording->WaitsFor(id)) {
      active.recording->FinishCall({id, data.at("time_us"), part("result"),
                                    part("error"), data.contains("hidden")});
    }
  }
}

void RecorderPlugin::OnSessionEvent(std::string_view name, Json data) {
  const int64_t time_us = data.value("time_us", NowUs());
  if (name == "events.dropped") {
    for (auto& [session, active] : active_) {
      if (!active.stopping) {
        active.recording->AddGap(
            time_us, ToText(data["count"]) + " events that came too fast");
      }
    }
    return;
  }
  const std::string session = TextOf(data, "session");
  const std::string tab = TextOf(data, "tab");
  if (Active* const active = Find(session)) {
    if (name == "blindfold.on" || name == "blindfold.off") {
      active->recording->SetBlindfold(time_us, name == "blindfold.on");
    } else if (name == "tab.address") {
      // If it is asked for, the tab is not there yet.
      active->recording->SetAddress(
          tab, time_us,
          FlagOf(data, "asked", false) ? "" : TextOf(data, "url"));
    } else if (name == "tab.title") {
      active->recording->SetTitle(tab, time_us, TextOf(data, "title"));
    } else if (!IsNewsForViewers(name)) {
      data.erase("session");
      data.erase("time_us");
      data.erase("number");
      active->recording->AddEvent(time_us, std::string(name), data);
    }
    if (name == "tab.ended") {
      active->recording->EndTab(tab, time_us);
    } else if (name == "session.ended") {
      End(std::move(*active), time_us, {});
      active_.erase(session);
    }
  }
  // What a person does in a viewer is no call, and calls under a blindfold are
  // hidden, but not that there is another tab. Input is told of a moment later.
  if ((name == "tab.opened" || name.starts_with("input.")) && !tab.empty() &&
      !tabs_[session].ended.contains(tab)) {
    tabs_[session].active = tab;
    if (Active* const active = Find(session)) {
      if (name == "tab.opened") {
        active->recording->OpenTab(tab, time_us);
      } else {
        active->recording->SetActiveTab(tab, time_us);
      }
    }
  }
  if (name == "session.ended") {
    tabs_.erase(session);
  } else if (name == "tab.ended") {
    Tabs& tabs = tabs_[session];
    tabs.ended.insert(tab);
    if (tabs.active == tab) {
      tabs.active.clear();
    }
  }
}

void RecorderPlugin::Follow(const std::string& session,
                            const std::string& tab) {
  // Set before the first notice, which comes on this thread.
  const auto follower = std::make_shared<uint64_t>(0);
  const t1000_status status = pictures_->Follow(
      tab,
      [this, session, tab, follower](const t1000_picture_notice& notice) {
        std::lock_guard lock(mutex_);
        OnNotice(session, tab, *follower, notice);
      },
      follower.get());
  if (status == T1000_OK) {
    active_[session].followers.insert(*follower);
  }
}

void RecorderPlugin::Listen(const std::string& session,
                            const std::string& tab) {
  const auto listener = std::make_shared<uint64_t>(0);
  const t1000_status status = sounds_->Listen(
      tab,
      [this, session, tab, listener](const t1000_sound* given) {
        std::lock_guard lock(mutex_);
        Active* const active = Find(session);
        // As in OnNotice().
        if (!active || !active->listeners.contains(*listener)) {
          return;
        }
        if (!given) {
          active->listeners.erase(*listener);
        } else if (auto sound = Read(*given)) {
          active->recording->PlaySound(tab, given->time_us, *std::move(sound));
        }
      },
      listener.get());
  if (status == T1000_OK) {
    active_[session].listeners.insert(*listener);
  }
}

void RecorderPlugin::FollowLog(const std::string& session,
                               const std::string& tab) {
  const auto follower = std::make_shared<uint64_t>(0);
  const t1000_status status = page_logs_->Follow(
      tab,
      [this, session, tab, follower](std::optional<std::string_view> json) {
        std::lock_guard lock(mutex_);
        OnLog(session, tab, *follower, json);
      },
      follower.get());
  Active& active = active_[session];
  active.recording->FollowLog(tab, NowUs());
  if (status == T1000_OK) {
    active.log_followers.insert(*follower);
  } else {
    active.recording->SetListening(tab, NowUs(), false);
  }
}

void RecorderPlugin::OnLog(const std::string& session,
                           const std::string& tab,
                           uint64_t follower,
                           std::optional<std::string_view> json) {
  const auto found = active_.find(session);
  // As in OnNotice().
  if (found == active_.end() ||
      !found->second.log_followers.contains(follower)) {
    return;
  }
  Active& active = found->second;
  if (json) {
    const Json log = Json::parse(*json);
    const RecordingIndex index = active.recording->recording().index();
    const int64_t end_us = active.stopping
                               ? active.stopping->time_us
                               : std::numeric_limits<int64_t>::max();
    const auto each = [&](const char* part, const auto& add) {
      for (Json entry : log.value(part, Json::array())) {
        const int64_t time_us = entry.at("time_us");
        entry.erase("time_us");
        if (time_us <= end_us) {
          add(time_us, std::move(entry));
        }
      }
    };
    each("listening", [&](int64_t time_us, const Json& listening) {
      active.recording->SetListening(tab, time_us, listening.at("on"));
    });
    if (index.has_console) {
      each("messages", [&](int64_t time_us, Json message) {
        active.recording->AddMessage(tab, time_us, std::move(message));
      });
    }
    if (index.has_network) {
      each("requests", [&](int64_t time_us, Json request) {
        active.recording->AddRequest(tab, time_us, std::move(request));
      });
    }
    if (const auto lost = log.find("lost");
        lost != log.end() && lost->at("time_us") <= end_us) {
      const auto count = [&lost](const char* what, bool is_recorded) {
        return is_recorded ? lost->value(what, uint64_t{0}) : 0;
      };
      active.recording->AddLostLog(
          lost->at("time_us"),
          {count("messages", index.has_console),
           count("errors", index.has_console),
           count("requests", index.has_network),
           count("failed", index.has_network), count("unknown", true)});
    }
    return;
  }
  active.recording->EndLog(
      tab, active.stopping ? active.stopping->time_us : NowUs());
  active.log_followers.erase(follower);
  if (active.stopping && active.log_followers.empty()) {
    const Stopping stopping = *active.stopping;
    End(std::move(active), stopping.time_us, stopping.done);
    active_.erase(found);
  }
}

void RecorderPlugin::OnNotice(const std::string& session,
                              const std::string& tab,
                              uint64_t follower,
                              const t1000_picture_notice& notice) {
  Active* const active = Find(session);
  // It may be of an earlier recording of the session.
  if (!active || !active->followers.contains(follower)) {
    return;
  }
  if (notice.kind == T1000_PICTURE_NEW) {
    if (const auto given = pictures_->Take(follower)) {
      active->recording->ShowPicture(tab, given->time_us, Read(given));
    }
  } else if (notice.kind == T1000_PICTURE_HIDDEN) {
    active->recording->HidePicture(tab);
  } else if (notice.kind == T1000_PICTURE_ENDED) {
    active->followers.erase(follower);
  }
  worker_->Post({});
}

void RecorderPlugin::OnCommand(uint64_t call,
                               std::string_view command,
                               std::string_view parameters,
                               const t1000_caller&) {
  const Json given = Json::parse(parameters);
  if (command == "recording.start") {
    StartRecording(call, given);
  } else if (command == "recording.stop") {
    StopRecording(call, TextOf(given, "session"));
  } else {
    worker_->Post([this, call, given, name = std::string(command)] {
      try {
        Reply(call, Look(name, given));
      } catch (const std::exception& error) {
        Reply(call, Refusal{"failed", error.what()});
      }
    });
  }
}

void RecorderPlugin::StartRecording(uint64_t call, const Json& parameters) {
  // The plugin may not have seen this session or all of its tabs.
  const t1000_status status = host_.Call(
      "session.list", "{}",
      [this, call, parameters](const plugin::Outcome& outcome) {
        Reply(call, outcome.ok ? Begin(parameters,
                                       Json::parse(outcome.json).at("sessions"))
                               : Answer(Refusal{"failed",
                                                "The sessions cannot be "
                                                "listed now. Try again."}));
      });
  if (status != T1000_OK) {
    Reply(call, Refusal{"shutting-down", "T1000 is shutting down."});
  }
}

RecorderPlugin::Answer RecorderPlugin::Begin(const Json& parameters,
                                             const Json& sessions) {
  const std::string session = TextOf(parameters, "session");
  Json info;
  for (const Json& each : sessions) {
    if (TextOf(each, "session") == session &&
        TextOf(each, "state") != "closing") {
      info = each;
    }
  }
  if (info.is_null()) {
    return Refusal{"unknown-session",
                   "There is no such session. Open one with session.open."};
  }
  std::lock_guard lock(mutex_);
  if (const auto active = active_.find(session); active != active_.end()) {
    return Refusal{"already-recording",
                   "This session is being recorded already, as " +
                       active->second.recording->recording().id() +
                       ". End that with recording.stop."};
  }
  RecordingOptions options;
  options.t1000_version = T1000_VERSION;
  options.session = session;
  options.name = TextOf(parameters, "name");
  options.start_us = NowUs();
  options.steps = FlagOf(parameters, "steps", true);
  options.video = FlagOf(parameters, "video", true);
  options.sound = sounds_ && FlagOf(parameters, "sound", true);
  options.console = page_logs_ && FlagOf(parameters, "console", true);
  options.network = page_logs_ && FlagOf(parameters, "network", true);
  options.on_problem = [host = host_](const std::string& problem) {
    host.LogWarning(problem);
  };
  Store::Started started = store_.Start(options);
  if (!started.recording) {
    return Refusal{"not-started", started.problem};
  }
  const std::string recording = started.recording->id();
  Active& active = active_[session];
  active.recording = std::make_unique<SessionRecording>(
      std::move(started.recording),
      [this, session, sound = options.video && options.sound,
       log = options.steps &&
             (options.console || options.network)](const std::string& tab) {
        Follow(session, tab);
        if (sound) {
          Listen(session, tab);
        }
        if (log) {
          FollowLog(session, tab);
        }
      });
  if (FlagOf(info, "blindfold", false)) {
    active.recording->SetBlindfold(options.start_us, true);
  }
  const std::string known = tabs_[session].active;
  std::string chosen;
  for (const Json& tab : info.value("tabs", Json::array())) {
    if (TextOf(tab, "state") == "open") {
      const std::string handle = TextOf(tab, "tab");
      active.recording->AddTab(handle);
      active.recording->SetAddress(
          handle, options.start_us,
          FlagOf(tab, "asked", false) ? "" : TextOf(tab, "url"));
      active.recording->SetTitle(handle, options.start_us,
                                 TextOf(tab, "title"));
      if (chosen.empty() || chosen != known) {
        chosen = handle;
      }
    }
  }
  active.recording->SetActiveTab(chosen, options.start_us);
  return Json{{"recording", recording},
              {"folder", store_.folder() + "/" + recording}};
}

void RecorderPlugin::StopRecording(uint64_t call, const std::string& session) {
  std::lock_guard lock(mutex_);
  Active* const active = Find(session);
  if (!active) {
    return Reply(call,
                 Refusal{"not-recording",
                         "This session is not being recorded. recording.list "
                         "shows what there is."});
  }
  // Not from the files: what could not be written is not in them.
  Stopping stopping{NowUs(), [this, call](const std::string& id,
                                          const Recording::Outcome& outcome) {
                      Reply(call, DescribeEnded(id, store_.folder() + "/" + id,
                                                outcome.index, outcome.steps));
                    }};
  if (active->log_followers.empty()) {
    End(std::move(*active), stopping.time_us, std::move(stopping.done));
    active_.erase(session);
    return;
  }
  active->stopping = std::move(stopping);
  for (const uint64_t follower : active->log_followers) {
    page_logs_->Unfollow(follower);  // See OnLog() for the rest.
  }
}

void RecorderPlugin::End(Active active, int64_t time_us, EndDone done) {
  for (const uint64_t follower : active.followers) {
    pictures_->Unfollow(follower);
  }
  for (const uint64_t listener : active.listeners) {
    sounds_->Unlisten(listener);
  }
  for (const uint64_t follower : active.log_followers) {
    page_logs_->Unfollow(follower);
  }
  worker_->Post([recording = std::shared_ptr<Recording>(
                     active.recording->Finish(time_us)),
                 done = std::move(done)]() mutable {
    const Recording::Outcome outcome = recording->WaitForEnd();
    if (done) {
      done(recording->id(), outcome);
    }
  });
}

std::optional<int64_t> RecorderPlugin::Tick() {
  std::lock_guard lock(mutex_);
  const int64_t now = NowUs();
  std::optional<int64_t> next;
  for (auto& [session, active] : active_) {
    active.recording->Tick(now);
    if (const auto due = active.recording->NextTick()) {
      next = next ? std::min(*next, *due) : *due;
    }
  }
  return next;
}

RecorderPlugin::Answer RecorderPlugin::Look(std::string_view command,
                                            const Json& parameters) const {
  if (command == "recording.list") {
    return DescribeList(store_.List());
  }
  const std::string id = TextOf(parameters, "recording");
  if (command == "recording.delete") {
    if (!store_.Read(id)) {
      return NoRecording(id);
    }
    if (const auto problem = store_.Delete(id)) {
      return Refusal{"not-deleted", *problem};
    }
    return Json::object();
  }
  const auto history = store_.Read(id);
  if (!history) {
    return NoRecording(id);
  }
  if (history->problem()) {
    return Refusal{"unreadable-recording", *history->problem()};
  }
  return LookAt(*history, command, parameters);
}

RecorderPlugin::Answer RecorderPlugin::LookAt(const HistoryReader& history,
                                              std::string_view command,
                                              const Json& parameters) const {
  if (command == "recording.steps") {
    HistoryReader::Filter filter;
    filter.first = parameters.value("first", filter.first);
    filter.last = parameters.value("last", filter.last);
    filter.text = TextOf(parameters, "text");
    filter.errors_only = FlagOf(parameters, "errors", false);
    return DescribeSteps(history, filter);
  }
  if (command == "recording.search") {
    return SearchLog(history,
                     {TextOf(parameters, "what"), TextOf(parameters, "text"),
                      FlagOf(parameters, "failed", false),
                      parameters.value("first", uint64_t{0})});
  }
  if (command == "recording.compare") {
    return CompareWith(history, parameters);
  }
  const uint64_t number = parameters.at("step");
  auto step = history.ReadStep(number);
  if (!step) {
    return NoStep(number);
  }
  if (command == "recording.step") {
    return DescribeStep(std::move(*step), history.ReadLog(number),
                        history.index().start_us);
  }
  const bool before = TextOf(parameters, "when") == "before";
  const auto png =
      history.ReadPicture(number, before ? HistoryReader::When::kBefore
                                         : HistoryReader::When::kAfter);
  if (!png) {
    return Refusal{"no-picture",
                   "This step has no such picture. recording.step tells which "
                   "it has, and only steps that do something have any."};
  }
  return Json{{"image", {{"mime", "image/png"}, {"data", ToBase64(*png)}}}};
}

RecorderPlugin::Answer RecorderPlugin::CompareWith(
    const HistoryReader& history,
    const Json& parameters) const {
  Compared first{&history, {}};
  Compared second{&history, {}};
  std::optional<HistoryReader> other;
  if (const std::string with = TextOf(parameters, "with");
      parameters.contains("with")) {
    other = store_.Read(with);
    if (!other) {
      return NoRecording(with);
    }
    if (other->problem()) {
      return Refusal{"unreadable-recording", *other->problem()};
    }
    second.history = &*other;
  }
  if (parameters.contains("first") != parameters.contains("second") ||
      (!other && !parameters.contains("first"))) {
    return Refusal{"bad-parameters",
                   "Give the steps \"first\" and \"second\", or another "
                   "recording as \"with\", or all three."};
  }
  if (parameters.contains("first")) {
    first.step = parameters["first"];
    second.step = parameters["second"];
    for (const Compared* const each : {&first, &second}) {
      if (!each->history->ReadStep(*each->step)) {
        return NoStep(*each->step);
      }
    }
  }
  return Compare(first, second);
}

}  // namespace
}  // namespace t1000::recorder

T1000_EXPORT_PLUGIN(t1000::recorder::RecorderPlugin, "recording", T1000_VERSION)
