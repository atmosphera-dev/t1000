// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_SCHEMA_H_
#define T1000_COMMANDS_SCHEMA_H_

#include <optional>
#include <string>

#include "commands/json.h"

namespace t1000 {

// The parameters of a command are described by a JSON Schema of this form, and
// by nothing beyond it, so that every published schema is also enforced:
//
//   {"type": "object",
//    "properties": {NAME: PROPERTY, ...},
//    "required": [NAME, ...],               (optional)
//    "additionalProperties": false}
//
// A PROPERTY has a "type" ("string", "integer", "boolean" or "array") and may
// have a "description", an "enum" (strings only), and a "minimum" and "maximum"
// (integers only). An array needs "items", which is again a schema of this
// form: its items are objects.

// Why |schema| is not of that form, or nothing.
std::optional<std::string> FindSchemaProblem(const Json& schema);

struct ParameterProblem {
  std::string field;    // Empty if |parameters| is not an object at all.
  std::string message;  // A sentence for the caller.
};

// Turns numbers like 800.0 into 800 where |schema| asks for an integer: in JSON
// Schema they are the same. Leaves alone what is not whole or does not fit.
void MakeWholeNumbersIntegers(const Json& schema, Json& parameters);

// The first thing about |parameters| that |schema| does not allow, or nothing.
// |schema| must be of the form above. Takes 800.0 for no integer, see above.
std::optional<ParameterProblem> FindParameterProblem(const Json& schema,
                                                     const Json& parameters);

}  // namespace t1000

#endif  // T1000_COMMANDS_SCHEMA_H_
