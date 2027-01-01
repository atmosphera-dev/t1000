// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/loader.h"

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string_view>

#include "commands/registry.h"
#include "plugins/text.h"

namespace t1000 {
namespace {

// The first words of the core's own commands and events, and of the log.
constexpr std::string_view kReservedIds[] = {
    "api",     "blindfold", "call",    "caller", "clipboard",  "command",
    "control", "download",  "events",  "files",  "filepicker", "help",
    "page",    "popup",     "session", "t1000",  "tab",        "wait"};

bool WorksWith(const t1000_entry& entry, uint32_t version) {
  return entry.interface_min <= version && version <= entry.interface_max;
}

std::string DescribeVersions(const t1000_entry& entry) {
  const std::string oldest = std::to_string(entry.interface_min);
  return entry.interface_min == entry.interface_max
             ? "version " + oldest
             : "versions " + oldest + " to " +
                   std::to_string(entry.interface_max);
}

LoadedEntry NotLoaded(std::string problem) {
  LoadedEntry loaded;
  loaded.problem = std::move(problem);
  return loaded;
}

}  // namespace

std::optional<std::string> FindEntryProblem(const t1000_entry& entry) {
  if (entry.struct_size < sizeof(t1000_entry)) {
    return "its t1000_plugin_entry is too small: " +
           std::to_string(entry.struct_size) + " bytes instead of " +
           std::to_string(sizeof(t1000_entry));
  }
  if (!WorksWith(entry, T1000_INTERFACE_VERSION)) {
    return "it was built for " + DescribeVersions(entry) +
           " of the plugin interface, and this T1000 has version " +
           std::to_string(T1000_INTERFACE_VERSION) +
           ". Use a plugin built for this T1000";
  }
  const std::string_view id = ToView(entry.id);
  if (!IsWord(id)) {
    return "its ID \"" + std::string(id) +
           "\" is not a word of lower-case letters, digits and \"-\"";
  }
  if (std::find(std::begin(kReservedIds), std::end(kReservedIds), id) !=
      std::end(kReservedIds)) {
    return "its ID \"" + std::string(id) + "\" is reserved for T1000 itself";
  }
  if (ToView(entry.version).empty()) {
    return "it does not give its version";
  }
  if (!entry.create) {
    return "it has no create()";
  }
  return std::nullopt;
}

std::optional<std::string> FindFunctionsProblem(
    const t1000_plugin_api* plugin) {
  if (!plugin) {
    return "create() returned no functions";
  }
  if (plugin->struct_size < sizeof(t1000_plugin_api)) {
    return "its t1000_plugin_api is too small: " +
           std::to_string(plugin->struct_size) + " bytes instead of " +
           std::to_string(sizeof(t1000_plugin_api));
  }
  if (!plugin->start || !plugin->stop) {
    return "it has no start() or no stop()";
  }
  return std::nullopt;
}

LoadedEntry LoadEntry(const std::string& path) {
  void* const library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!library) {
    LoadedEntry failed = NotLoaded(dlerror());
    std::error_code error;
    failed.lacks_something = std::filesystem::exists(path, error);
    return failed;
  }
  LoadedEntry loaded;
  loaded.entry =
      static_cast<const t1000_entry*>(dlsym(library, "t1000_plugin_entry"));
  if (!loaded.entry) {
    return NotLoaded(
        "it does not export t1000_plugin_entry, so it is not a T1000 plugin");
  }
  if (const auto problem = FindEntryProblem(*loaded.entry)) {
    return NotLoaded(*problem);
  }
  return loaded;
}

std::string DescribeLack(const std::string& problem) {
  constexpr std::string_view kNoFile =
      ": cannot open shared object file: No such file or directory";
  return problem.ends_with(kNoFile)
             ? problem.substr(0, problem.size() - kNoFile.size()) +
                   " is not there"
             : problem;
}

}  // namespace t1000
