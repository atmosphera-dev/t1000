// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/no_recording.h"

#include <cstdlib>
#include <utility>

#include "commands/schema_parts.h"

namespace t1000 {

void RegisterNoRecording(CommandRegistry& registry, const std::string& why) {
  const std::string off = "Recording is off: " + why + ".";
  CommandDefinition command;
  command.name = "recording.start";
  command.description =
      "Would record a session, but cannot on this machine. " + off;
  // As in plugins/recorder/plugin.cc. A test compares both.
  command.schema = ObjectSchema(
      {{"session", TextProperty("The session, from session.open.")},
       {"name", TextProperty("What this is about, for later.")},
       {"video", FlagProperty("Without it: true.")},
       {"sound", FlagProperty("What the page plays, in the video. Without it: "
                              "true.")},
       {"steps", FlagProperty("Without it: true.")},
       {"console", FlagProperty("What pages say in their console, with the "
                                "steps. Without it: true.")},
       {"network", FlagProperty("What pages load, and what fails, with the "
                                "steps. Without it: true.")}},
      {"session"});
  command.handler = [off](const CommandCall&, const CommandDone& reply) {
    reply(AlwaysVisible(Failed(
        "recording-off",
        off + " Everything else works. Tell the user: the recorder needs the "
              "FFmpeg that it was built with, and T1000 has to be started "
              "again after that is there.")));
  };
  if (registry.Register(std::move(command))) {
    std::abort();
  }
}

}  // namespace t1000
