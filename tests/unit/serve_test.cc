// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/serve.h"

#include <gtest/gtest.h>

#include "cli/exit_codes.h"

namespace t1000 {
namespace {

TEST(ServeTest, NeedsTheRightAlloyBeforeAnythingElse) {
  ServeOptions options;
  options.config = "/no/such/file";
  EXPECT_EQ(Serve(options, MakeAbiStatus("other", "expected")),
            kExitWrongAlloyBuild);
  EXPECT_EQ(Serve(options, MakeAbiStatus("same", "same")),
            kExitWrongConfiguration);
}

TEST(ChooseConfigFileTest, OnlyTheUsualFileMayBeMissing) {
  EXPECT_EQ(ChooseConfigFile("/no/such/file", "/dev/null"), "/no/such/file");
  EXPECT_EQ(ChooseConfigFile("", "/dev/null"), "/dev/null");
  EXPECT_EQ(ChooseConfigFile("", "/no/such/file"), std::nullopt);
  EXPECT_EQ(ChooseConfigFile("", std::nullopt), std::nullopt);
}

TEST(ChoosePluginsTest, AddsItsOwnLast) {
  Config config;
  config.plugins = {{"/a.so", {}}};
  config.recorder.settings = {{"folder", "/r"}};
  config.mcp.settings = {{"port", 7}};
  const auto plugins = ChoosePlugins(config, "/opt/lib", {true, true});
  ASSERT_EQ(plugins.size(), 3u);
  EXPECT_EQ(plugins[0].path, "/a.so");
  EXPECT_FALSE(plugins[0].optional);
  EXPECT_EQ(plugins[1].path, "/opt/lib/plugins/t1000-recorder.so");
  EXPECT_EQ(plugins[1].config, Json({{"folder", "/r"}}));
  EXPECT_TRUE(plugins[1].optional);
  EXPECT_EQ(plugins[2].path, "/opt/lib/plugins/t1000-mcp.so");
  EXPECT_EQ(plugins[2].config, Json({{"port", 7}}));
  EXPECT_FALSE(plugins[2].optional);
}

TEST(ChoosePluginsTest, DoesWhatTheConfigurationSays) {
  Config config;
  EXPECT_TRUE(ChoosePlugins(config, "/opt/lib", {}).empty());
  config.mcp.enabled = config.recorder.enabled = false;
  EXPECT_TRUE(ChoosePlugins(config, "/opt/lib", {true, true}).empty());
  config.mcp.enabled = config.recorder.enabled = true;
  EXPECT_EQ(ChoosePlugins(config, "/opt/lib", {}).size(), 2u);
}

TEST(FindNoRecordingTest, NamesTheReason) {
  Config config;
  EXPECT_EQ(FindNoRecording(config, "/opt/lib", {}),
            "this T1000 was built without the recorder");
  EXPECT_EQ(FindNoRecording(config, "/opt/lib", {true, true}),
            "/opt/lib/plugins/t1000-recorder.so is not there");
  config.recorder.enabled = false;
  EXPECT_EQ(FindNoRecording(config, "/opt/lib", {true, true}),
            "recorder.enabled is false");
}

TEST(ReadyLineTest, SaysWhatIsRunning) {
  EXPECT_EQ(ReadyLine("/a/config.json", 2),
            "t1000 is ready (plugins: 2, configuration: /a/config.json)");
  EXPECT_EQ(ReadyLine(std::nullopt, 0),
            "t1000 is ready (plugins: 0, configuration: none)");
  EXPECT_EQ(ReadyLine("/a\nb\r.json", 0),
            "t1000 is ready (plugins: 0, configuration: /a\\nb\\r.json)");
}

TEST(WithViewerTest, OnlyThisMachineUnlessTheConfigurationSaysMore) {
  const ApiOptions usual = WithViewer({});
  ASSERT_TRUE(usual.websocket);
  EXPECT_EQ(usual.websocket->listen, "127.0.0.1");
  EXPECT_TRUE(usual.socket);

  ApiOptions own;
  own.socket = false;
  own.websocket = WebSocketOptions();
  own.websocket->listen = "192.0.2.1";
  own.websocket->port = 7;
  own = WithViewer(own);
  EXPECT_EQ(own.websocket->listen, "192.0.2.1");
  EXPECT_EQ(own.websocket->port, 7);
  EXPECT_FALSE(own.socket);
}

TEST(ViewerLineTest, KeepsTheTokenOutOfLogs) {
  const std::string link = "http://127.0.0.1:1/#token=t";
  EXPECT_NE(ViewerLine(link, true).find(link), std::string::npos);
  const std::string logged = ViewerLine(link, false);
  EXPECT_EQ(logged.find("token"), std::string::npos);
  EXPECT_NE(logged.find("t1000 viewer"), std::string::npos);
}

}  // namespace
}  // namespace t1000
