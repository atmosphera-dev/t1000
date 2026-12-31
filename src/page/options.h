// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_PAGE_OPTIONS_H_
#define T1000_PAGE_OPTIONS_H_

#include <string>
#include <vector>

#include "page/tree.h"

namespace t1000 {

// Whether |place| is a list to choose from: a drop-down list, a list box or a
// combobox. Not if one can write into it: then its value is that text.
bool IsChoice(const NodePlace& place);

// Whether several of its options can be chosen at once. Pressing one that is
// chosen takes it away then.
bool TakesSeveral(const NodePlace& choice);

// The options in it, from the top. Those in groups too.
std::vector<NodePlace> OptionsOf(const PageTree& tree, const NodePlace& choice);

// Whether one of |options| is not disabled.
bool CanChoose(const std::vector<NodePlace>& options);

// The first option that reads |text|, one that can be chosen if there is any.
// Nothing if there is none.
NodePlace OptionThatReads(const std::vector<NodePlace>& options,
                          const std::string& text);

// Says that there is no option |wanted|, and which there are.
std::string DescribeOptions(const std::vector<NodePlace>& options,
                            const std::string& wanted);

}  // namespace t1000

#endif  // T1000_PAGE_OPTIONS_H_
