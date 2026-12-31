// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/serve.h"

#include <unistd.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <thread>
#include <utility>

#include "api/access.h"
#include "api/viewer_link.h"
#include "cli/exit_codes.h"
#include "config/config.h"
#include "engine/alloy_engine.h"
#include "plugins/host.h"
#include "plugins/loader.h"
#include "serve/ready_notice.h"
#include "serve/service.h"
#include "serve/stop_signals.h"

namespace t1000 {
namespace {

constexpr BuiltPlugins kBuiltPlugins{.recorder = T1000_WITH_RECORDER,
                                     .mcp = T1000_WITH_MCP};

// |text| with its line breaks made visible, so that it stays on one line.
std::string OnOneLine(const std::string& text) {
  std::string line;
  for (const char character : text) {
    if (character == '\n') {
      line += "\\n";
    } else if (character == '\r') {
      line += "\\r";
    } else {
      line += character;
    }
  }
  return line;
}

// Called from any thread. One write for each line keeps them apart.
void WriteLog(const std::string& line) {
  std::cerr << line + "\n";
}

int Fail(const std::string& message, int exit_code) {
  WriteLog("t1000: " + message);
  return exit_code;
}

// Where this program is, with the libraries it came with.
std::filesystem::path OwnDirectory() {
  std::error_code error;
  return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
}

// Stops the service. A signal that comes meanwhile ends the sessions by force.
void StopService(Service& service, StopSignals& signals) {
  std::thread watcher([&] {
    while (signals.Wait()) {
      WriteLog("t1000: ending the sessions by force");
      service.ForceSessions();
    }
  });
  service.Stop();
  signals.Release();
  watcher.join();
}

}  // namespace

std::optional<std::filesystem::path> ChooseConfigFile(
    const std::string& given,
    const std::optional<std::filesystem::path>& standard) {
  if (!given.empty()) {
    return given;
  }
  // If it cannot be told whether it exists, reading it gives the error.
  std::error_code error;
  return standard && (std::filesystem::exists(*standard, error) || error)
             ? standard
             : std::nullopt;
}

std::vector<PluginFile> ChoosePlugins(
    const Config& config,
    const std::filesystem::path& own_directory,
    const BuiltPlugins& built) {
  std::vector<PluginFile> plugins = config.plugins;
  const auto own = own_directory / "plugins";
  if (config.recorder.enabled.value_or(built.recorder)) {
    plugins.push_back({own / "t1000-recorder.so", config.recorder.settings,
                       /*optional=*/true});
  }
  if (config.mcp.enabled.value_or(built.mcp)) {
    plugins.push_back({own / "t1000-mcp.so", config.mcp.settings});
  }
  return plugins;
}

std::string FindNoRecording(const Config& config,
                            const std::filesystem::path& own_directory,
                            const BuiltPlugins& built) {
  if (!config.recorder.enabled.value_or(true)) {
    return "recorder.enabled is false";
  }
  if (!config.recorder.enabled && !built.recorder) {
    return "this T1000 was built without the recorder";
  }
  const LoadedEntry recorder =
      LoadEntry(own_directory / "plugins/t1000-recorder.so");
  return recorder.entry ? "" : DescribeLack(recorder.problem);
}

std::string ReadyLine(const std::optional<std::filesystem::path>& config_file,
                      size_t plugins) {
  return "t1000 is ready (plugins: " + std::to_string(plugins) +
         ", configuration: " +
         (config_file ? OnOneLine(config_file->string())
                      : std::string("none")) +
         ")";
}

ApiOptions WithViewer(ApiOptions api) {
  if (!api.websocket) {
    api.websocket = WebSocketOptions();
  }
  return api;
}

std::string ViewerLine(const std::string& link, bool terminal) {
  return terminal ? "Watch your agents, and take control: " + link
                  : "The viewer is on. \"t1000 viewer\" prints its link.";
}

UsualSettings FindUsualSettings() {
  const auto file = ChooseConfigFile(
      "",
      DefaultConfigFile(std::getenv("XDG_CONFIG_HOME"), std::getenv("HOME")));
  const ConfigResult read = file ? ReadConfig(*file) : ConfigResult();
  std::string no_recording =
      FindNoRecording(read.config, OwnDirectory(), kBuiltPlugins);
  if (!read.error.empty()) {
    return {AdLists{"", read.error}, {}, std::move(no_recording)};
  }
  return {FindAdLists(read.config.ad_lists, OwnDirectory()), read.config.cards,
          std::move(no_recording)};
}

int Serve(const ServeOptions& options, const AbiStatus& abi) {
  if (!abi.matches) {
    return Fail(AbiMismatchMessage(abi), kExitWrongAlloyBuild);
  }
  const auto file = ChooseConfigFile(
      options.config,
      DefaultConfigFile(std::getenv("XDG_CONFIG_HOME"), std::getenv("HOME")));
  const ConfigResult read = file ? ReadConfig(*file) : ConfigResult();
  if (!read.error.empty()) {
    return Fail(read.error, kExitWrongConfiguration);
  }
  const AdLists lists = FindAdLists(read.config.ad_lists, OwnDirectory());
  if (!lists.error.empty()) {
    return Fail(lists.error, kExitWrongConfiguration);
  }
  WriteLog(DescribeAdLists(lists));
  // From here on, a signal waits until the start is over.
  StopSignals signals;
  const LoadedSources plugins =
      LoadPlugins(ChoosePlugins(read.config, OwnDirectory(), kBuiltPlugins));
  if (!plugins.error.empty()) {
    return Fail(plugins.error, kExitNotStarted);
  }
  if (!plugins.lack.empty()) {
    WriteLog("recording is off: " + plugins.lack);
  }
  Service service(
      [&lists, &read](std::shared_ptr<TaskQueue> core) {
        return std::make_shared<AlloyEngine>(std::move(core),
                                             lists.directory.string(),
                                             read.config.cards, WriteLog);
      },
      SessionOptionsFrom(read.config), WriteLog);
  auto problem = service.Start(plugins.sources, plugins.lack);
  const auto runtime =
      RuntimeDirectory(std::getenv("XDG_RUNTIME_DIR"), geteuid());
  if (!problem) {
    problem = service.OfferApi(
        options.viewer ? WithViewer(read.config.api) : read.config.api,
        {runtime});
  }
  if (!problem) {
    std::cout << ReadyLine(file, plugins.sources.size()) << std::endl;
    if (options.viewer) {
      const FoundViewerLink found = FindViewerLink(runtime);
      std::cout << (found.error.empty()
                        ? ViewerLine(found.link, isatty(STDOUT_FILENO))
                        : found.error)
                << std::endl;
    }
    TellReady(std::getenv("NOTIFY_SOCKET"));
    signals.Wait();
  }
  StopService(service, signals);
  return problem ? Fail(*problem, kExitNotStarted) : kExitOk;
}

}  // namespace t1000
