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
#include "serve/options.h"

namespace t1000 {

// Runs `t1000 serve` until a signal ends it. Returns the exit code. Writes one
// line to stdout when it is ready, and everything else to stderr.
int Serve(const ServeOptions& options, const AbiStatus& abi);

// The file to read, or nothing to use the defaults. |given| is the one the
// command line names, or "". |standard| only counts if it exists.
std::optional<std::filesystem::path> ChooseConfigFile(
    const std::string& given,
    const std::optional<std::filesystem::path>& standard);

// The plugins to start, in this order. The one for MCP comes from
// |own_directory|, if it is |built| and not turned off, or if it is turned on.
// It is the last: agents then find the commands of all others.
std::vector<PluginFile> ChoosePlugins(
    const Config& config,
    const std::filesystem::path& own_directory,
    bool built);

std::string ReadyLine(const std::optional<std::filesystem::path>& config_file,
                      size_t plugins);

}  // namespace t1000

#endif  // T1000_SERVE_SERVE_H_
