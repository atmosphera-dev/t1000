// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_TEXT_DIFF_H_
#define T1000_RECORDER_TEXT_DIFF_H_

#include <string>
#include <vector>

#include "index.h"

namespace t1000::recorder {

// The lines a person would read in |json|: those of a text with several lines
// as they are, and any other value as "path.to.it: value".
std::vector<std::string> ToLines(const Json& json);

// What turns |before| into |after|: lines that went, with "-" in front, and
// lines that came, with "+", in the order they are in.
std::vector<std::string> DiffLines(const std::vector<std::string>& before,
                                   const std::vector<std::string>& after);

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_TEXT_DIFF_H_
