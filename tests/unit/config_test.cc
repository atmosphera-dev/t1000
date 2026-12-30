// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "config/config.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace t1000 {
namespace {

using std::chrono::minutes;

TEST(ParseConfigTest, HasDefaults) {
  const ConfigResult result = ParseConfig("{}", "/etc");
  EXPECT_EQ(result.error, "");
  EXPECT_EQ(result.config.idle_timeout, minutes(480));
  EXPECT_EQ(result.config.max_sessions, 0u);
  EXPECT_EQ(result.config.mcp.enabled, std::nullopt);
  EXPECT_EQ(result.config.mcp.settings, Json::object());
  EXPECT_TRUE(result.config.api.socket);
  EXPECT_FALSE(result.config.api.websocket);
  EXPECT_TRUE(result.config.plugins.empty());
}

TEST(ParseConfigTest, GivesTheMcpPluginItsSettings) {
  const ConfigResult result = ParseConfig(R"({"mcp": {
    "enabled": true, "listen": "box.lan", "port": 65535, "token_file": "../t",
    "hosts": ["a"], "origins": []
  }})",
                                          "/etc/t1000");
  EXPECT_EQ(result.error, "");
  EXPECT_EQ(result.config.mcp.enabled, true);
  EXPECT_EQ(result.config.mcp.settings, Json({{"listen", "box.lan"},
                                              {"port", 65535},
                                              {"token_file", "/etc/t1000/../t"},
                                              {"hosts", {"a"}},
                                              {"origins", Json::array()}}));
}

TEST(ParseConfigTest, KnowsWhereTheFilterListsAre) {
  EXPECT_EQ(ParseConfig("{}", "/etc").config.ad_lists.lists, std::nullopt);
  const auto lists = [](const std::string& value) {
    return ParseConfig("{\"adblock\": {\"lists\": " + value + "}}", "/etc");
  };
  EXPECT_EQ(lists("\"/srv/lists\"").config.ad_lists.lists, "/srv/lists");
  EXPECT_EQ(lists("\"lists\"").config.ad_lists.lists, "/etc/lists");
  EXPECT_EQ(lists("\"\"").error,
            "adblock.lists must be a text that is not empty");
}

TEST(ParseConfigTest, CanTurnAdBlockingOff) {
  EXPECT_TRUE(ParseConfig("{}", "/etc").config.ad_lists.enabled);
  const auto enabled = [](const std::string& value) {
    return ParseConfig("{\"adblock\": {\"enabled\": " + value + "}}", "/etc");
  };
  EXPECT_TRUE(enabled("true").config.ad_lists.enabled);
  EXPECT_FALSE(enabled("false").config.ad_lists.enabled);
  EXPECT_EQ(enabled("0").error, "adblock.enabled must be true or false");
}

TEST(ParseConfigTest, KnowsWhichGraphicsCardToUse) {
  const auto card = [](const std::string& value) {
    return ParseConfig("{\"graphics\": {\"card\": " + value + "}}", "/etc");
  };
  for (const ConfigResult& any :
       {ParseConfig("{}", "/etc"), ParseConfig("{\"graphics\": {}}", "/etc"),
        card("\"auto\"")}) {
    EXPECT_EQ(any.error, "");
    EXPECT_TRUE(any.config.cards.enabled);
    EXPECT_EQ(any.config.cards.node, "");
  }
  EXPECT_FALSE(card("\"none\"").config.cards.enabled);
  const CardsConfig one = card("\"/dev/dri/renderD129\"").config.cards;
  EXPECT_TRUE(one.enabled);
  EXPECT_EQ(one.node, "/dev/dri/renderD129");
  for (const char* const wrong : {"\"\"", "true", "\"renderD128\""}) {
    EXPECT_EQ(card(wrong).error,
              "graphics.card must be \"auto\", \"none\" or the path of a "
              "render node, like \"/dev/dri/renderD128\"");
  }
}

TEST(ParseConfigTest, GivesTheRecorderItsFolder) {
  const ConfigResult result = ParseConfig(
      R"({"recorder": {"enabled": false, "folder": "films"}})", "/etc/t1000");
  EXPECT_EQ(result.error, "");
  EXPECT_EQ(result.config.recorder.enabled, false);
  EXPECT_EQ(result.config.recorder.settings,
            Json({{"folder", "/etc/t1000/films"}}));
  EXPECT_EQ(ParseConfig("{}", "/etc").config.recorder.settings, Json::object());
}

TEST(ParseConfigTest, ReadsThePublicApi) {
  for (const char* text : {R"({"api": {}})", R"({"api": {"socket": {}}})",
                           R"({"api": {"socket": {"enabled": true}}})"}) {
    const ConfigResult result = ParseConfig(text, "/etc");
    EXPECT_EQ(result.error, "");
    EXPECT_TRUE(result.config.api.socket) << text;
  }
  EXPECT_FALSE(ParseConfig(R"({"api": {"socket": {"enabled": false}}})", "/etc")
                   .config.api.socket);
}

TEST(ParseConfigTest, TurnsTheWebSocketOnOnlyIfAsked) {
  for (const char* text : {R"({"api": {"websocket": {}}})",
                           R"({"api": {"websocket": {"port": 1}}})",
                           R"({"api": {"websocket": {"enabled": false}}})"}) {
    const ConfigResult result = ParseConfig(text, "/etc");
    EXPECT_EQ(result.error, "");
    EXPECT_FALSE(result.config.api.websocket) << text;
  }
  const ConfigResult usual =
      ParseConfig(R"({"api": {"websocket": {"enabled": true}}})", "/etc");
  ASSERT_TRUE(usual.config.api.websocket) << usual.error;
  EXPECT_EQ(usual.config.api.websocket->listen, "127.0.0.1");
  EXPECT_EQ(usual.config.api.websocket->port, 0);
  EXPECT_EQ(usual.config.api.websocket->token_file, std::nullopt);
  const ConfigResult all = ParseConfig(R"({"api": {"websocket": {
    "enabled": true, "listen": "box.lan", "port": 65535, "token_file": "t",
    "hosts": ["a"], "origins": ["https://b"]
  }}})",
                                       "/etc/t1000");
  ASSERT_TRUE(all.config.api.websocket) << all.error;
  EXPECT_EQ(all.config.api.websocket->listen, "box.lan");
  EXPECT_EQ(all.config.api.websocket->port, 65535);
  EXPECT_EQ(all.config.api.websocket->token_file, "/etc/t1000/t");
  EXPECT_EQ(all.config.api.websocket->hosts, std::vector<std::string>{"a"});
  EXPECT_EQ(all.config.api.websocket->origins,
            std::vector<std::string>{"https://b"});
}

TEST(ParseConfigTest, ReadsEveryKey) {
  const ConfigResult result = ParseConfig(R"({
    // One line.
    "sessions": {"idle_timeout_minutes": 0, "max": 3},
    "input": {"pointer": "natural"},
    /* Several
       lines. */
    "plugins": [
      {"path": "/opt/a.so"},
      {"path": "../b.so", "config": {"x": [1]}}
    ]
  })",
                                          "/etc/t1000");
  EXPECT_EQ(result.error, "");
  EXPECT_EQ(result.config.idle_timeout, minutes(0));
  EXPECT_EQ(result.config.max_sessions, 3u);
  EXPECT_EQ(result.config.pointer, PointerStyle::kNatural);
  ASSERT_EQ(result.config.plugins.size(), 2u);
  EXPECT_EQ(result.config.plugins[0].path, "/opt/a.so");
  EXPECT_EQ(result.config.plugins[0].config, Json::object());
  EXPECT_EQ(result.config.plugins[1].path, "/etc/t1000/../b.so");
  EXPECT_EQ(result.config.plugins[1].config, Json({{"x", {1}}}));
}

TEST(ParseConfigTest, AddsCertificateRulesToTheDefaults) {
  const std::string fingerprint(64, 'a');
  const std::string rules = R"("accept": [
    {"name": "NAS.example.", "addresses": "local-network"},
    {"name": "*.shop.example", "addresses": "any", "fingerprint": ")" +
                            std::string(64, 'A') + R"("},
    {"name": "::1", "addresses": "this-machine"}])";
  const std::vector<CertificateRule> own = {
      {"nas.example", AddressScope::kLocalNetwork, ""},
      {"*.shop.example", AddressScope::kAny, fingerprint},
      {"[::1]", AddressScope::kThisMachine, ""}};
  std::vector<CertificateRule> all = DefaultCertificateRules();
  EXPECT_EQ(ParseConfig("{}", "/etc").config.certificates, all);
  all.insert(all.end(), own.begin(), own.end());

  const ConfigResult added =
      ParseConfig("{\"certificates\": {" + rules + "}}", "/etc");
  EXPECT_EQ(added.error, "");
  EXPECT_EQ(added.config.certificates, all);
  const ConfigResult alone = ParseConfig(
      "{\"certificates\": {\"defaults\": false, " + rules + "}}", "/etc");
  EXPECT_EQ(alone.error, "");
  EXPECT_EQ(alone.config.certificates, own);
  EXPECT_TRUE(ParseConfig(R"({"certificates": {"defaults": false}})", "/etc")
                  .config.certificates.empty());
}

TEST(ParseConfigTest, NeverTakesACertificateRuleWithoutNameAndAddresses) {
  const auto error_of = [](const std::string& rule) {
    return ParseConfig(R"({"certificates": {"accept": [)" + rule + "]}}", "/")
        .error;
  };
  for (const char* rule :
       {R"({"addresses": "any"})", R"({"name": "", "addresses": "any"})",
        R"({"name": "*", "addresses": "any"})",
        R"({"name": "*.", "addresses": "any"})",
        R"({"name": "a.*.home", "addresses": "any"})",
        R"({"name": "192.168.0.0/16", "addresses": "any"})",
        R"({"name": "https://nas.home", "addresses": "any"})"}) {
    EXPECT_NE(error_of(rule).find("certificates.accept[0].name"),
              std::string::npos)
        << rule << ": " << error_of(rule);
  }
  for (const char* rule : {R"({"name": "a.home"})",
                           R"({"name": "a.home", "addresses": "10.0.0.1"})"}) {
    EXPECT_NE(error_of(rule).find("certificates.accept[0].addresses"),
              std::string::npos)
        << rule << ": " << error_of(rule);
  }
  EXPECT_NE(error_of(R"({"name": "a.home", "addresses": "any",
                         "fingerprint": "ab"})")
                .find("certificates.accept[0].fingerprint"),
            std::string::npos);
}

TEST(ParseConfigTest, NamesTheKeyThatIsWrong) {
  const std::vector<std::pair<const char*, const char*>> wrong = {
      {"[]", "the configuration must be an object"},
      {R"({"session": {}})", "unknown key \"session\""},
      {R"({"sessions": 1})", "sessions must be an object"},
      {R"({"sessions": {"min": 1}})", "unknown key \"sessions.min\""},
      {R"({"sessions": {"max": -1}})", "sessions.max must be a whole number"},
      {R"({"sessions": {"max": 1.5}})", "sessions.max must be a whole number"},
      {R"({"sessions": {"max": null}})", "sessions.max must be a whole number"},
      {R"({"sessions": {"idle_timeout_minutes": "8"}})",
       "sessions.idle_timeout_minutes must be a whole number from 0 to "
       "52560000"},
      {R"({"sessions": {"idle_timeout_minutes": 52560001}})",
       "sessions.idle_timeout_minutes must be"},
      {R"({"input": 1})", "input must be an object"},
      {R"({"input": {"mouse": 1}})", "unknown key \"input.mouse\""},
      {R"({"input": {"pointer": "fast"}})",
       "input.pointer must be \"direct\" or \"natural\""},
      {R"({"input": {"pointer": 1}})",
       "input.pointer must be \"direct\" or \"natural\""},
      {R"({"mcp": true})", "mcp must be an object"},
      {R"({"mcp": {"address": "a"}})", "unknown key \"mcp.address\""},
      {R"({"mcp": {"enabled": 1}})", "mcp.enabled must be true or false"},
      {R"({"mcp": {"listen": ""}})", "mcp.listen must be a text"},
      {R"({"mcp": {"port": 65536}})",
       "mcp.port must be a whole number from 0 to 65535"},
      {R"({"mcp": {"token_file": 1}})", "mcp.token_file must be a text"},
      {R"({"mcp": {"hosts": "a"}})", "mcp.hosts must be a list"},
      {R"({"mcp": {"origins": ["a", 1]}})", "mcp.origins[1] must be a text"},
      {R"({"recorder": 1})", "recorder must be an object"},
      {R"({"recorder": {"path": "a"}})", "unknown key \"recorder.path\""},
      {R"({"recorder": {"folder": ""}})", "recorder.folder must be a text"},
      {R"({"recorder": {"enabled": 0}})",
       "recorder.enabled must be true or false"},
      {R"({"api": []})", "api must be an object"},
      {R"({"api": {"sockets": {}}})", "unknown key \"api.sockets\""},
      {R"({"api": {"socket": false}})", "api.socket must be an object"},
      {R"({"api": {"socket": {"path": "a"}}})",
       "unknown key \"api.socket.path\""},
      {R"({"api": {"socket": {"enabled": 1}}})",
       "api.socket.enabled must be true or false"},
      {R"({"api": {"websocket": true}})", "api.websocket must be an object"},
      {R"({"api": {"websocket": {"url": 1}}})",
       "unknown key \"api.websocket.url\""},
      {R"({"api": {"websocket": {"enabled": "yes"}}})",
       "api.websocket.enabled must be true or false"},
      {R"({"api": {"websocket": {"port": -1}}})",
       "api.websocket.port must be a whole number from 0 to 65535"},
      {R"({"api": {"websocket": {"origins": [""]}}})",
       "api.websocket.origins[0] must be a text"},
      {R"({"plugins": {}})", "plugins must be a list"},
      {R"({"plugins": ["a.so"]})", "plugins[0] must be an object"},
      {R"({"plugins": [{"path": "a"}, {}]})", "plugins[1].path must be"},
      {R"({"plugins": [{"path": ""}]})", "plugins[0].path must be"},
      {R"({"plugins": [{"path": "a", "id": 1}]})",
       "unknown key \"plugins[0].id\""},
      {R"({"plugins": [{"path": "a", "config": 1}]})",
       "plugins[0].config must be an object"},
      {"{\n\"plugins\": [,]}", "line 2"},
      {R"({"sessions": {"max": 1e1000}})", "1e1000"},
  };
  for (const auto& [text, error] : wrong) {
    const std::string actual = ParseConfig(text, "/etc").error;
    EXPECT_NE(actual.find(error), std::string::npos) << text << ": " << actual;
  }
}

TEST(ParseConfigTest, RefusesNulBytes) {
  EXPECT_NE(ParseConfig(std::string_view("{}\0{\"a\": 1}", 11), "/etc").error,
            "");
}

class ReadConfigTest : public testing::Test {
 protected:
  void SetUp() override {
    directory_ = std::filesystem::path(testing::TempDir()) /
                 ("t1000-config-" + std::to_string(getpid()));
    std::filesystem::create_directories(directory_);
  }
  void TearDown() override { std::filesystem::remove_all(directory_); }

  std::filesystem::path Write(const std::string& text) {
    const std::filesystem::path file = directory_ / "config.json";
    std::ofstream(file) << text;
    return file;
  }

  std::filesystem::path directory_;
};

TEST_F(ReadConfigTest, PluginPathsStartAtTheFile) {
  const ConfigResult result =
      ReadConfig(Write(R"({"plugins": [{"path": "a.so"}]})"));
  EXPECT_EQ(result.error, "");
  EXPECT_EQ(result.config.plugins.at(0).path, directory_ / "a.so");
}

TEST_F(ReadConfigTest, FollowsLinksInPluginPaths) {
  std::filesystem::create_directories(directory_ / "releases/v1");
  std::ofstream(directory_ / "releases/a.so") << "plugin";
  std::filesystem::create_directory_symlink("releases/v1",
                                            directory_ / "current");
  const ConfigResult result =
      ReadConfig(Write(R"({"plugins": [{"path": "current/../a.so"}]})"));
  EXPECT_TRUE(std::filesystem::exists(result.config.plugins.at(0).path))
      << result.config.plugins.at(0).path;
}

TEST_F(ReadConfigTest, ErrorsNameTheFile) {
  const std::filesystem::path file = Write("{\"a\": 1}");
  EXPECT_EQ(ReadConfig(file).error, file.string() + ": unknown key \"a\"");
  for (const std::filesystem::path& unreadable :
       {directory_ / "missing.json", directory_, Write("")}) {
    EXPECT_NE(
        ReadConfig(unreadable).error.find("cannot read " + unreadable.string()),
        std::string::npos)
        << unreadable;
  }
}

TEST(DefaultConfigFileTest, FollowsTheVariables) {
  EXPECT_EQ(DefaultConfigFile("/xdg", "/home/a"), "/xdg/t1000/config.json");
  for (const char* unusable : {(const char*)nullptr, "", "relative"}) {
    EXPECT_EQ(DefaultConfigFile(unusable, "/home/a"),
              "/home/a/.config/t1000/config.json");
    EXPECT_EQ(DefaultConfigFile(unusable, unusable), std::nullopt);
  }
}

}  // namespace
}  // namespace t1000
