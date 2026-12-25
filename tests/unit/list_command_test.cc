// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/list_command.h"

#include <gtest/gtest.h>

#include "command_recorder.h"

namespace t1000 {
namespace {

class ListCommandTest : public CommandTest {
 protected:
  ListCommandTest() { RegisterListCommand(registry_); }

  void Add(const std::string& name, Audience audience) {
    EXPECT_FALSE(registry_->Register({name, "Does " + name + ".", schema_,
                                      [](const CommandCall&, CommandDone) {},
                                      audience}));
  }

  const Json schema_ = {{"type", "object"},
                        {"properties", {{"a", {{"type", "string"}}}}},
                        {"additionalProperties", false}};
};

TEST_F(ListCommandTest, DescribesWhatIsThereNow) {
  Add("b.b", Audience::kPerson);
  EXPECT_EQ(Call("command.list").value()["commands"].size(), 2u);
  Add("a.a", Audience::kAgent);
  const Json list = Call("command.list").value()["commands"];
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[0], Json({{"name", "a.a"},
                           {"description", "Does a.a."},
                           {"schema", schema_},
                           {"audience", "agent"}}));
  EXPECT_EQ(list[1]["audience"], "person");
  EXPECT_EQ(list[2]["name"], "command.list");
  EXPECT_EQ(list[2]["audience"], "internal");
}

}  // namespace
}  // namespace t1000
