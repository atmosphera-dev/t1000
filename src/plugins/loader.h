// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PLUGINS_LOADER_H_
#define T1000_PLUGINS_LOADER_H_

#include <optional>
#include <string>

#include "t1000/plugin.h"

namespace t1000 {

// Why this T1000 cannot use a plugin with this entry, or nothing.
std::optional<std::string> FindEntryProblem(const t1000_entry& entry);

// The same for the functions create() gave. |plugin| may be null.
std::optional<std::string> FindFunctionsProblem(const t1000_plugin_api* plugin);

struct LoadedEntry {
  const t1000_entry* entry = nullptr;  // Valid until the process ends.
  std::string problem;                 // Set if there is no entry.
  // The file is there, but not all that it needs from the system, as far as the
  // system says. |problem| is what that said.
  bool lacks_something = false;
};

// Loads the shared library and never unloads it. |path| must be absolute. The
// library's own start-up code runs before anything can be checked.
LoadedEntry LoadEntry(const std::string& path);

// The |problem| of an entry that lacks something, in few words if it is a
// library: "libavformat.so.63 is not there".
std::string DescribeLack(const std::string& problem);

}  // namespace t1000

#endif  // T1000_PLUGINS_LOADER_H_
