// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SCHEMA_PARTS_H_
#define T1000_COMMANDS_SCHEMA_PARTS_H_

#include <string>

#include "commands/json.h"

namespace t1000 {

// Parts of the schemas (see schema.h) of the core's commands.

Json ObjectSchema(Json properties, Json required = Json::array());

Json TextProperty(const std::string& description);
Json FlagProperty(const std::string& description);
// Not negative.
Json NumberProperty(const std::string& description);

// Of objects of this schema.
Json ListProperty(const std::string& description, Json items);

Json SessionProperty();
Json TabProperty();
// |what| of a new tab: "Width". |standard| is what it is without it.
Json SizeProperty(const std::string& what, int standard);

}  // namespace t1000

#endif  // T1000_COMMANDS_SCHEMA_PARTS_H_
