// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SERVE_SERVE_H_
#define T1000_SERVE_SERVE_H_

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "alloy/abi_check.h"
#include "config/config.h"
#include "engine/ad_lists.h"
#include "serve/options.h"

namespace t1000 {

// What Serve() takes with the usual configuration.
struct UsualSettings {
  AdLists lists;
  CardsConfig cards;
  std::string no_recording;  // See FindNoRecording().
};
UsualSettings FindUsualSettings();

// Runs `t1000 serve` until a signal ends it. Returns the exit code. Writes to
// stdout when it is ready: one line, and one more about the viewer if |options|
// ask for it. Everything else goes to stderr.
int Serve(const ServeOptions& options, const AbiStatus& abi);

// The file to read, or nothing to use the defaults. |given| is the one the
// command line names, or "". |standard| only counts if it exists.
std::optional<std::filesystem::path> ChooseConfigFile(
    const std::string& given,
    const std::optional<std::filesystem::path>& standard);

// The plugins that come with T1000 and were built with it.
struct BuiltPlugins {
  bool recorder = false;
  bool mcp = false;
};

// The plugins to start, in this order. T1000's own come from |own_directory|,
// if they are |built| and not turned off, or if they are turned on. The one for
// MCP is the last: agents then find the commands of all others.
std::vector<PluginFile> ChoosePlugins(
    const Config& config,
    const std::filesystem::path& own_directory,
    const BuiltPlugins& built);

// Why `t1000 serve` could not record with this |config|. Empty if it can. Loads
// the recorder to find out.
std::string FindNoRecording(const Config& config,
                            const std::filesystem::path& own_directory,
                            const BuiltPlugins& built);

std::string ReadyLine(const std::optional<std::filesystem::path>& config_file,
                      size_t plugins);

// |api| with the WebSocket, which the viewer needs. If the configuration has
// turned it on already, that counts; otherwise only this machine gets there.
ApiOptions WithViewer(ApiOptions api);

// Where the viewer is. The |link| has the token, so it is only for the
// |terminal| of a person, not for a log.
std::string ViewerLine(const std::string& link, bool terminal);

}  // namespace t1000

#endif  // T1000_SERVE_SERVE_H_
