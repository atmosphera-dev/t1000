// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_REMOTE_VALUE_H_
#define T1000_DEVTOOLS_REMOTE_VALUE_H_

#include <string>

#include "commands/json.h"

namespace t1000 {

// A value of a page as the developer tools describe it (a "RemoteObject"), as
// text like in a browser's console: texts as they are, and of an object its
// first properties.
std::string DescribeRemote(const Json& value);

// The arguments of a console.log() as one text. The first one may be a format
// with "%s" and the like.
std::string DescribeArguments(const Json& arguments);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_REMOTE_VALUE_H_
