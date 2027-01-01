// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SERVE_OPTIONS_H_
#define T1000_SERVE_OPTIONS_H_

#include <string>

namespace t1000 {

struct ServeOptions {
  std::string config;   // The configuration file. Empty: the usual one.
  bool viewer = false;  // Offer the page for people, whatever that file says.
};

}  // namespace t1000

#endif  // T1000_SERVE_OPTIONS_H_
