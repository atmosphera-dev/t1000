// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_UNIT_SCRIPTED_PLUGIN_H_
#define T1000_TESTS_UNIT_SCRIPTED_PLUGIN_H_

#include <functional>
#include <list>
#include <mutex>
#include <string>
#include <string_view>

#include "plugins/text.h"
#include "t1000/plugin.h"

namespace t1000 {

// A plugin inside the test program. The test writes its functions, and uses the
// host as a plugin does.
struct ScriptedPlugin {
  std::function<t1000_status()> create = [] { return T1000_OK; };
  std::function<t1000_status()> start = [] { return T1000_OK; };
  std::function<void()> stop = [] {};
  std::function<void(const std::string& name, const std::string& json)>
      on_event = [](const std::string&, const std::string&) {};
  std::function<void(uint64_t call,
                     const std::string& command,
                     const std::string& parameters)>
      on_command = [](uint64_t, const std::string&, const std::string&) {};
  std::string last_caller;  // Of the last command: "person Ann".

  // Set before create() runs:
  std::string config;
  t1000_host* host = nullptr;
  const t1000_host_api* api = nullptr;

  void Log(std::string_view message) const {
    api->log(host, T1000_LOG_INFO, Borrow(message));
  }
  void SetError(std::string_view message) const {
    api->set_error(host, Borrow(message));
  }
  t1000_status Subscribe(std::string_view prefix) const {
    return api->subscribe(host, Borrow(prefix));
  }
  t1000_status Register(std::string_view name,
                        std::string_view schema =
                            R"({"type":"object","properties":{},)"
                            R"("additionalProperties":false})",
                        int32_t audience = T1000_FOR_AGENTS,
                        int32_t page_use = T1000_PAGE_NONE) const {
    return api->register_command(host, Borrow(name), Borrow("For the test."),
                                 Borrow(schema), audience, page_use);
  }
  t1000_status Reply(uint64_t call,
                     std::string_view json,
                     int32_t outcome = T1000_RESULT) const {
    return api->reply(host, call, outcome, Borrow(json));
  }

  // |done| gets the text, after "error " if it is an error.
  t1000_status Call(std::string_view command,
                    std::string_view parameters,
                    std::function<void(const std::string&)> done,
                    const t1000_caller* caller = nullptr,
                    uint64_t* number = nullptr) const {
    Calls::iterator open;
    {
      std::lock_guard lock(calls_mutex_);
      open = calls_.insert(calls_.end(), {this, std::move(done), {}});
      open->self = open;
    }
    const t1000_status status = api->call(
        host, Borrow(command), Borrow(parameters), caller,
        [](void* user_data, int32_t outcome, t1000_string json) {
          auto* const mine = static_cast<OpenCall*>(user_data);
          mine->done((outcome == T1000_RESULT ? "" : "error ") +
                     ToString(json));
          mine->plugin->Forget(mine->self);
        },
        &*open, number);
    if (status != T1000_OK) {
      Forget(open);
    }
    return status;
  }

 private:
  // Those of a plugin that does not start are never completed.
  struct OpenCall;
  using Calls = std::list<OpenCall>;
  struct OpenCall {
    const ScriptedPlugin* plugin;
    std::function<void(const std::string&)> done;
    Calls::iterator self;
  };

  void Forget(Calls::iterator call) const {
    Calls ended;  // Destroyed without the lock.
    std::lock_guard lock(calls_mutex_);
    ended.splice(ended.end(), calls_, call);
  }

  mutable std::mutex calls_mutex_;
  mutable Calls calls_;  // Guarded by |calls_mutex_|.
};

// The entry of the plugin with the ID "one", "two" or "three", for |Number| 1,
// 2 or 3. The test sets |plugin| before it starts it.
template <int Number>
struct ScriptedEntry {
  static inline ScriptedPlugin* plugin = nullptr;

  static constexpr t1000_plugin_api kFunctions = {
      sizeof(t1000_plugin_api),
      0,
      [](void* self) { return static_cast<ScriptedPlugin*>(self)->start(); },
      [](void* self) { static_cast<ScriptedPlugin*>(self)->stop(); },
      [](void* self, t1000_string name, t1000_string json) {
        static_cast<ScriptedPlugin*>(self)->on_event(ToString(name),
                                                     ToString(json));
      },
      [](void* self,
         uint64_t call,
         t1000_string command,
         t1000_string parameters,
         const t1000_caller* caller) {
        auto* const mine = static_cast<ScriptedPlugin*>(self);
        mine->last_caller =
            (caller->kind == T1000_PERSON ? "person " : "agent ") +
            ToString(caller->label);
        mine->on_command(call, ToString(command), ToString(parameters));
      },
      nullptr,
  };

  static constexpr t1000_entry kEntry = {
      sizeof(t1000_entry),
      T1000_INTERFACE_VERSION,
      T1000_INTERFACE_VERSION,
      0,
      Number == 1   ? t1000_string{"one", 3}
      : Number == 2 ? t1000_string{"two", 3}
                    : t1000_string{"three", 5},
      T1000_STRING("1.0"),
      [](t1000_host* host,
         const t1000_host_api* api,
         t1000_string config,
         const t1000_plugin_api** functions,
         void** self) {
        plugin->host = host;
        plugin->api = api;
        plugin->config = ToString(config);
        *functions = &kFunctions;
        *self = plugin;
        return plugin->create();
      },
  };
};

}  // namespace t1000

#endif  // T1000_TESTS_UNIT_SCRIPTED_PLUGIN_H_
