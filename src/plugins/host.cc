// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/host.h"

#include <map>
#include <mutex>
#include <utility>

#include "plugins/loader.h"
#include "plugins/text.h"

namespace t1000 {
namespace {

std::string DescribeProblem(const std::string& path,
                            const std::string& problem) {
  return "Cannot use the plugin " + path + ": " + problem +
         (problem.ends_with('.') ? "" : ".");
}

// Plugins are never destroyed (see plugin.h). This keeps them reachable.
Plugin* Keep(std::unique_ptr<Plugin> plugin) {
  static std::mutex mutex;
  static auto* const kept = new std::vector<std::unique_ptr<Plugin>>();
  std::lock_guard lock(mutex);
  return kept->emplace_back(std::move(plugin)).get();
}

// A message about two plugins with the same ID, or nothing.
std::optional<std::string> FindSameId(
    const std::vector<PluginSource>& sources) {
  std::map<std::string, std::string> paths;
  for (const PluginSource& source : sources) {
    const std::string id = ToString(source.entry->id);
    const auto [other, added] = paths.emplace(id, source.path);
    if (!added) {
      return DescribeProblem(
          source.path,
          "its ID \"" + id + "\" is also that of " + other->second);
    }
  }
  return std::nullopt;
}

}  // namespace

LoadedSources LoadPlugins(const std::vector<PluginFile>& files) {
  LoadedSources loaded;
  for (const PluginFile& file : files) {
    const LoadedEntry plugin = LoadEntry(file.path);
    if (file.optional && plugin.lacks_something) {
      loaded.lack = DescribeLack(plugin.problem);
      continue;
    }
    if (!plugin.entry) {
      loaded.error = DescribeProblem(file.path, plugin.problem);
      return loaded;
    }
    loaded.sources.push_back({file.path, plugin.entry, file.config});
  }
  return loaded;
}

PluginHost::PluginHost(std::shared_ptr<TaskQueue> core,
                       std::shared_ptr<CommandRegistry> registry,
                       std::shared_ptr<EventBus> events,
                       LogSink log,
                       std::shared_ptr<PictureSource> pictures)
    : core_(std::move(core)),
      registry_(std::move(registry)),
      events_(std::move(events)),
      log_(std::move(log)),
      pictures_(std::move(pictures)) {}

std::optional<std::string> PluginHost::Start(
    const std::vector<PluginSource>& sources) {
  if (auto same = FindSameId(sources)) {
    return same;
  }
  for (const PluginSource& source : sources) {
    Plugin* const plugin = Keep(std::make_unique<Plugin>(
        *source.entry, ToText(source.config), registry_, log_, pictures_));
    events_->AddObserver(
        [plugin](const Event& event) { plugin->DeliverEvent(event); });
    if (const auto problem = plugin->Start()) {
      return DescribeProblem(source.path, *problem);
    }
    started_.push_back(plugin);
    plugin->Log(T1000_LOG_INFO, "started version " +
                                    ToString(source.entry->version) + " from " +
                                    source.path);
  }
  return std::nullopt;
}

void PluginHost::Stop() {
  if (std::exchange(stopped_, true)) {
    return;
  }
  for (Plugin* const plugin : started_) {
    plugin->RefuseCalls();
  }
  registry_->RefuseNewCalls();
  for (auto plugin = started_.rbegin(); plugin != started_.rend(); ++plugin) {
    registry_->EndCallsOf((*plugin)->id());
    // After the completions of those calls.
    core_->Post([stopping = *plugin] { stopping->BeginStop(); });
    (*plugin)->Join();
  }
  registry_->EndAllCalls();
}

}  // namespace t1000
