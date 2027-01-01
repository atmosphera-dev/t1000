// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugins/loader.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "plugins/host.h"
#include "scripted_plugin.h"

namespace t1000 {
namespace {

std::string PluginPath(const std::string& name) {
  return std::string(T1000_TEST_PLUGINS) + "/" + name + ".so";
}

bool Contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

// The problem of a good entry after |change|, "" if there is none.
template <typename Change>
std::string EntryProblem(const Change& change) {
  t1000_entry entry = ScriptedEntry<1>::kEntry;
  change(entry);
  return FindEntryProblem(entry).value_or("");
}

template <typename Change>
std::string FunctionsProblem(const Change& change) {
  t1000_plugin_api functions = ScriptedEntry<1>::kFunctions;
  change(functions);
  return FindFunctionsProblem(&functions).value_or("");
}

TEST(FindEntryProblemTest, AcceptsAGoodEntry) {
  EXPECT_EQ(EntryProblem([](t1000_entry&) {}), "");
  // From a later header, which has more members.
  EXPECT_EQ(EntryProblem([](t1000_entry& entry) { entry.struct_size += 8; }),
            "");
  EXPECT_EQ(EntryProblem([](t1000_entry& entry) { entry.interface_max = 9; }),
            "");
}

TEST(FindEntryProblemTest, ComparesTheVersions) {
  const std::string one = EntryProblem([](t1000_entry& entry) {
    entry.interface_min = entry.interface_max = 7;
  });
  EXPECT_TRUE(Contains(one, "version 7 of")) << one;
  EXPECT_TRUE(Contains(one, "has version 0")) << one;
  const std::string several = EntryProblem([](t1000_entry& entry) {
    entry.interface_min = 7;
    entry.interface_max = 9;
  });
  EXPECT_TRUE(Contains(several, "versions 7 to 9")) << several;
}

TEST(FindEntryProblemTest, NamesWhatIsWrong) {
  EXPECT_TRUE(
      Contains(EntryProblem([](t1000_entry& entry) { entry.struct_size = 48; }),
               "48 bytes instead of 56"));
  EXPECT_TRUE(Contains(
      EntryProblem([](t1000_entry& entry) { entry.version = {nullptr, 0}; }),
      "version"));
  EXPECT_TRUE(
      Contains(EntryProblem([](t1000_entry& entry) { entry.create = nullptr; }),
               "create()"));
  for (const char* id : {"", "One", "a.b", "call", "events", "command",
                         "session", "t1000", "tab"}) {
    EXPECT_TRUE(Contains(
        EntryProblem([id](t1000_entry& entry) { entry.id = Borrow(id); }),
        "\"" + std::string(id) + "\""))
        << id;
  }
}

TEST(FindFunctionsProblemTest, NamesWhatIsWrong) {
  EXPECT_EQ(FunctionsProblem([](t1000_plugin_api&) {}), "");
  EXPECT_EQ(FunctionsProblem([](t1000_plugin_api& functions) {
              functions.on_event = nullptr;
              functions.on_command = nullptr;
              functions.struct_size += 8;
            }),
            "");
  EXPECT_TRUE(FindFunctionsProblem(nullptr));
  EXPECT_NE(FunctionsProblem(
                [](t1000_plugin_api& functions) { functions.struct_size = 8; }),
            "");
  EXPECT_NE(FunctionsProblem(
                [](t1000_plugin_api& functions) { functions.start = nullptr; }),
            "");
  EXPECT_NE(FunctionsProblem(
                [](t1000_plugin_api& functions) { functions.stop = nullptr; }),
            "");
}

TEST(LoadEntryTest, LoadsARealPlugin) {
  const LoadedEntry loaded = LoadEntry(PluginPath("visit_c"));
  ASSERT_TRUE(loaded.entry) << loaded.problem;
  EXPECT_EQ(ToString(loaded.entry->id), "visit-c");
}

TEST(LoadEntryTest, SaysWhyAFileIsNoPlugin) {
  EXPECT_TRUE(
      Contains(LoadEntry("/no/such/file.so").problem, "/no/such/file.so"));
  EXPECT_TRUE(Contains(LoadEntry(PluginPath("broken_entry")).problem,
                       "does not export t1000_plugin_entry"));
  EXPECT_TRUE(
      Contains(LoadEntry(PluginPath("broken_version")).problem, "version 1"));
}

TEST(LoadPluginsTest, KeepsTheOrderAndStopsAtTheFirstProblem) {
  const LoadedSources good = LoadPlugins(
      {{PluginPath("visit_c"), {{"a", 1}}}, {PluginPath("broken_start"), {}}});
  EXPECT_EQ(good.error, "");
  ASSERT_EQ(good.sources.size(), 2u);
  EXPECT_EQ(good.sources[0].path, PluginPath("visit_c"));
  EXPECT_EQ(good.sources[0].config, Json({{"a", 1}}));
  EXPECT_EQ(ToString(good.sources[1].entry->id), "broken");
  const LoadedSources bad =
      LoadPlugins({{PluginPath("visit_c"), {}}, {PluginPath("no"), {}}});
  EXPECT_TRUE(Contains(bad.error, "Cannot use the plugin " + PluginPath("no")));
}

TEST(LoadEntryTest, KnowsAFileThatLacksALibrary) {
  const LoadedEntry lacking = LoadEntry(PluginPath("broken_library"));
  EXPECT_FALSE(lacking.entry);
  EXPECT_TRUE(lacking.lacks_something);
  EXPECT_EQ(DescribeLack(lacking.problem), "libabsent.so.63 is not there");
  EXPECT_FALSE(LoadEntry("/no/such/file.so").lacks_something);
  EXPECT_FALSE(LoadEntry(PluginPath("broken_entry")).lacks_something);
}

TEST(DescribeLackTest, KeepsWhatElseTheSystemSays) {
  const std::string version =
      "/usr/lib/libavcodec.so.63: version `LIBAVCODEC_63' not found";
  EXPECT_EQ(DescribeLack(version), version);
}

TEST(LoadPluginsTest, GoesOnOnlyWithoutAnOptionalOneThatLacksSomething) {
  const PluginFile good{PluginPath("visit_c"), {}};
  const LoadedSources without =
      LoadPlugins({{PluginPath("broken_library"), {}, true}, good});
  EXPECT_EQ(without.error, "");
  EXPECT_EQ(without.lack, "libabsent.so.63 is not there");
  ASSERT_EQ(without.sources.size(), 1u);
  EXPECT_EQ(without.sources[0].path, good.path);

  EXPECT_NE(LoadPlugins({{PluginPath("broken_library"), {}}, good}).error, "");
  // These are not the system's fault.
  EXPECT_NE(LoadPlugins({{PluginPath("no"), {}, true}, good}).error, "");
  EXPECT_NE(LoadPlugins({{PluginPath("broken_entry"), {}, true}}).error, "");
}

}  // namespace
}  // namespace t1000
