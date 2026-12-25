// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The T1000 plugin interface for C++17, on top of plugin.h. Read the comments
// there first: they say when each function is called, on which thread, and how
// long text is valid. This header adds classes, and keeps exceptions inside the
// plugin. It needs no library.
//
//   class Example final : public t1000::plugin::Plugin {
//    public:
//     Example(t1000::plugin::Host host, std::string_view config)
//         : host_(host) {}
//     void Start() override { host_.LogInfo("hello"); }
//
//    private:
//     const t1000::plugin::Host host_;
//   };
//   T1000_EXPORT_PLUGIN(Example, "example", "1.0")
#ifndef T1000_PLUGIN_HPP_
#define T1000_PLUGIN_HPP_

#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "t1000/plugin.h"

namespace t1000 {
namespace plugin {

// How a call to a command ended. |json| is the command's result, or the error
// as described at T1000_ERROR.
struct Outcome {
  bool ok;
  std::string_view json;
};

// Runs on the delivery thread. An exception is written to the log.
using Completion = std::function<void(const Outcome& outcome)>;

inline t1000_string Borrow(std::string_view text) {
  return {text.data(), text.size()};
}

inline std::string_view View(t1000_string text) {
  return text.data ? std::string_view(text.data, text.size)
                   : std::string_view();
}

// |text|, which must be UTF-8, as a JSON string with its quotes.
inline std::string JsonString(std::string_view text) {
  constexpr char kHex[] = "0123456789abcdef";
  std::string json = "\"";
  for (const char character : text) {
    const auto byte = static_cast<unsigned char>(character);
    if (byte < 0x20) {
      json += "\\u00";
      json += kHex[byte >> 4];
      json += kHex[byte & 15];
      continue;
    }
    if (character == '"' || character == '\\') {
      json += '\\';
    }
    json += character;
  }
  return json + "\"";
}

// An error for Host::ReplyError(). See T1000_ERROR for both parts.
inline std::string ErrorJson(std::string_view code, std::string_view message) {
  return "{\"code\":" + JsonString(code) +
         ",\"message\":" + JsonString(message) + "}";
}

// Throws std::runtime_error if |status| is a failure. |what| is what was tried.
inline void Require(t1000_status status, const std::string& what) {
  if (status != T1000_OK) {
    throw std::runtime_error(what + " failed with status " +
                             std::to_string(status));
  }
}

// T1000, for the plugin to call from any thread. Copies are the same host, and
// work until the process ends. What the functions return is explained in
// plugin.h.
class Host {
 public:
  Host(t1000_host* host, const t1000_host_api* api) : host_(host), api_(api) {}

  void LogError(std::string_view message) const noexcept {
    api_->log(host_, T1000_LOG_ERROR, Borrow(message));
  }
  void LogWarning(std::string_view message) const noexcept {
    api_->log(host_, T1000_LOG_WARNING, Borrow(message));
  }
  void LogInfo(std::string_view message) const noexcept {
    api_->log(host_, T1000_LOG_INFO, Borrow(message));
  }

  // For the functions of an additional part.
  t1000_host* handle() const noexcept { return host_; }
  const void* GetApi(std::string_view id) const noexcept {
    return api_->get_api(host_, Borrow(id));
  }

  t1000_status Subscribe(std::string_view prefix) const noexcept {
    return api_->subscribe(host_, Borrow(prefix));
  }

  t1000_status RegisterCommand(
      std::string_view name,
      std::string_view description,
      std::string_view schema,
      int32_t audience = T1000_FOR_AGENTS,
      int32_t page_use = T1000_PAGE_NONE) const noexcept {
    return api_->register_command(host_, Borrow(name), Borrow(description),
                                  Borrow(schema), audience, page_use);
  }

  // |done| must not be empty. It is destroyed after it has run, or here if this
  // returns a failure. If start fails, neither happens. Without |caller|, the
  // plugin calls for itself. |*number| gets the number of the call, for
  // Cancel().
  t1000_status Call(std::string_view command,
                    std::string_view parameters,
                    Completion done,
                    const t1000_caller* caller = nullptr,
                    uint64_t* number = nullptr) const;
  t1000_status Cancel(uint64_t number) const noexcept {
    return api_->cancel(host_, number);
  }

  t1000_status Reply(uint64_t call, std::string_view result) const noexcept {
    return api_->reply(host_, call, T1000_RESULT, Borrow(result));
  }
  t1000_status ReplyError(uint64_t call,
                          std::string_view error) const noexcept {
    return api_->reply(host_, call, T1000_ERROR, Borrow(error));
  }
  // Answers with what another call has returned.
  t1000_status Reply(uint64_t call, const Outcome& outcome) const noexcept {
    return outcome.ok ? Reply(call, outcome.json)
                      : ReplyError(call, outcome.json);
  }

  // For the functions below, which report what the plugin throws.
  void SetError(std::string_view message) const noexcept {
    api_->set_error(host_, Borrow(message));
  }

 private:
  struct Pending;
  static void Complete(void* user_data, int32_t outcome, t1000_string json);

  t1000_host* host_;
  const t1000_host_api* api_;
};

struct Host::Pending {
  Host host;
  Completion done;
};

inline t1000_status Host::Call(std::string_view command,
                               std::string_view parameters,
                               Completion done,
                               const t1000_caller* caller,
                               uint64_t* number) const {
  auto pending = std::make_unique<Pending>(Pending{*this, std::move(done)});
  const t1000_status status =
      api_->call(host_, Borrow(command), Borrow(parameters), caller, Complete,
                 pending.get(), number);
  if (status == T1000_OK) {
    // Complete() owns it, and may have deleted it already.
    static_cast<void>(pending.release());
  }
  return status;
}

// Runs |action|. If it throws, gives the reason to |report| and returns false.
template <typename Action, typename Report>
bool Guard(const Action& action, const Report& report) noexcept {
  try {
    action();
    return true;
  } catch (const std::exception& error) {
    report(error.what());
  } catch (...) {
    report("unknown exception");
  }
  return false;
}

inline void Host::Complete(void* user_data,
                           int32_t outcome,
                           t1000_string json) {
  const std::unique_ptr<Pending> pending(static_cast<Pending*>(user_data));
  Guard([&] { pending->done({outcome == T1000_RESULT, View(json)}); },
        [&](const char* reason) {
          pending->host.LogError(std::string("a completion threw: ") + reason);
        });
}

// Base of a plugin. T1000 calls everything on the plugin's delivery thread,
// including the constructor, which takes (Host host, std::string_view config),
// and the destructor. The constructor and Start() throw to fail; T1000 shows
// what() to the person who started it.
class Plugin {
 public:
  Plugin() = default;
  Plugin(const Plugin&) = delete;
  Plugin& operator=(const Plugin&) = delete;
  virtual ~Plugin() = default;

  virtual void Start() {}
  // The plugin is destroyed after this, or after a Start() that threw.
  virtual void Stop() {}
  // An exception is written to the log.
  virtual void OnEvent(std::string_view /*name*/, std::string_view /*json*/) {}
  // An exception is written to the log and, if there is no answer yet, is the
  // answer: the error "failed".
  virtual void OnCommand(uint64_t /*call*/,
                         std::string_view /*command*/,
                         std::string_view /*parameters*/,
                         const t1000_caller& /*caller*/) {}
};

// The functions T1000 calls, for the plugin class |Type|.
template <typename Type>
class Glue {
 public:
  static t1000_status Create(t1000_host* host,
                             const t1000_host_api* api,
                             t1000_string config,
                             const t1000_plugin_api** functions,
                             void** self) {
    const Host the_host(host, api);
    const bool created = Guard(
        [&] {
          *self = new Glue(the_host,
                           std::make_unique<Type>(the_host, View(config)));
        },
        [&](const char* reason) { the_host.SetError(reason); });
    *functions = &kFunctions;
    return created ? T1000_OK : T1000_E_FAILED;
  }

 private:
  Glue(Host host, std::unique_ptr<Plugin> plugin)
      : host_(host), plugin_(std::move(plugin)) {}

  static t1000_status Start(void* self) {
    Glue* const glue = static_cast<Glue*>(self);
    if (Guard([&] { glue->plugin_->Start(); },
              [&](const char* reason) { glue->host_.SetError(reason); })) {
      return T1000_OK;
    }
    delete glue;  // Stop() will not be called.
    return T1000_E_FAILED;
  }

  static void Stop(void* self) {
    const std::unique_ptr<Glue> glue(static_cast<Glue*>(self));
    Guard([&] { glue->plugin_->Stop(); },
          [&](const char* reason) { glue->LogThrow("Stop()", reason); });
  }

  static void OnEvent(void* self, t1000_string name, t1000_string json) {
    Glue* const glue = static_cast<Glue*>(self);
    Guard([&] { glue->plugin_->OnEvent(View(name), View(json)); },
          [&](const char* reason) { glue->LogThrow("OnEvent()", reason); });
  }

  static void OnCommand(void* self,
                        uint64_t call,
                        t1000_string command,
                        t1000_string parameters,
                        const t1000_caller* caller) {
    Glue* const glue = static_cast<Glue*>(self);
    Guard(
        [&] {
          glue->plugin_->OnCommand(call, View(command), View(parameters),
                                   *caller);
        },
        [&](const char* reason) {
          glue->LogThrow("OnCommand()", reason);
          glue->host_.ReplyError(
              call, ErrorJson("failed",
                              "The plugin could not run this command. See the "
                              "log of T1000."));
        });
  }

  void LogThrow(const char* function, const char* reason) const {
    host_.LogError(std::string(function) + " threw: " + reason);
  }

  static constexpr t1000_plugin_api kFunctions = {
      sizeof(t1000_plugin_api), 0, Start, Stop, OnEvent, OnCommand, nullptr};

  const Host host_;
  const std::unique_ptr<Plugin> plugin_;
};

}  // namespace plugin
}  // namespace t1000

// Exports the plugin class |Type|. Use it once in a library, outside of any
// namespace. |id| and |version| are string literals, see t1000_entry.
#define T1000_EXPORT_PLUGIN(Type, id, version)                     \
  extern "C" T1000_EXPORT const t1000_entry t1000_plugin_entry = { \
      sizeof(t1000_entry),                                         \
      T1000_INTERFACE_VERSION,                                     \
      T1000_INTERFACE_VERSION,                                     \
      0,                                                           \
      T1000_STRING(id),                                            \
      T1000_STRING(version),                                       \
      t1000::plugin::Glue<Type>::Create};

#endif  // T1000_PLUGIN_HPP_
