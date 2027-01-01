// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_HOST_H_
#define T1000_PLUGINS_HOST_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "commands/event_bus.h"
#include "commands/json.h"
#include "commands/registry.h"
#include "core/task_queue.h"
#include "plugins/plugin.h"
#include "t1000/plugin.h"

namespace t1000 {

struct PluginFile {
  std::string path;  // Absolute.
  Json config = Json::object();
  // T1000 can do without it if the system lacks something that it needs.
  bool optional = false;
};

struct PluginSource {
  std::string path;                    // For messages.
  const t1000_entry* entry = nullptr;  // Without a problem (see loader.h).
  Json config = Json::object();
};

struct LoadedSources {
  std::vector<PluginSource> sources;
  std::string error;  // Names the file and the reason. Empty if all loaded.
  // What the system lacks for the optional one. Empty if that has loaded, too.
  std::string lack;
};

// Loads all files in this order, or stops at the first that does not work. At
// most one may be optional.
LoadedSources LoadPlugins(const std::vector<PluginFile>& files);

// Runs plugins on the core's commands and events. Not for the core thread,
// which must be running until this is destroyed.
class PluginHost {
 public:
  PluginHost(std::shared_ptr<TaskQueue> core,
             std::shared_ptr<CommandRegistry> registry,
             std::shared_ptr<EventBus> events,
             LogSink log,
             std::shared_ptr<PictureSource> pictures = nullptr);
  PluginHost(const PluginHost&) = delete;
  PluginHost& operator=(const PluginHost&) = delete;
  ~PluginHost() { Stop(); }

  // Starts them one after the other. If one fails, returns a message that names
  // the file and the reason; those started before it go on until Stop(). Only
  // once.
  std::optional<std::string> Start(const std::vector<PluginSource>& sources);

  // Ends the registry's work and stops the plugins in reverse order. Waits for
  // them. The calls of a plugin end before it stops, all others when the last
  // plugin has stopped. Does nothing the second time.
  void Stop();

 private:
  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<CommandRegistry> registry_;
  const std::shared_ptr<EventBus> events_;
  const LogSink log_;
  const std::shared_ptr<PictureSource> pictures_;
  std::vector<Plugin*> started_;
  bool stopped_ = false;
};

}  // namespace t1000

#endif  // T1000_PLUGINS_HOST_H_
