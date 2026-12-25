// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CLI_EXIT_CODES_H_
#define T1000_CLI_EXIT_CODES_H_

namespace t1000 {

struct GuestCheckResult;

inline constexpr int kExitOk = 0;
inline constexpr int kExitCheckFailed = 1;
inline constexpr int kExitNotStarted = 1;
inline constexpr int kExitWrongArguments = 2;
inline constexpr int kExitWrongConfiguration = 2;
inline constexpr int kExitWrongAlloyBuild = 3;

int ExitCodeFor(const GuestCheckResult& result);

}  // namespace t1000

#endif  // T1000_CLI_EXIT_CODES_H_
