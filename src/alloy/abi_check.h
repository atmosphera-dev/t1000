// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ALLOY_ABI_CHECK_H_
#define T1000_ALLOY_ABI_CHECK_H_

#include <string>

namespace t1000 {

struct AbiStatus {
  bool matches = false;
  std::string actual;  // Empty if the library reported no hash.
  std::string expected;
};

// False if either hash is null.
bool AbiMatches(const char* actual, const char* expected);

AbiStatus MakeAbiStatus(const char* actual, const char* expected);

// Compares the loaded libcef.so with the headers T1000 was built against. Run
// this before any other Alloy call.
AbiStatus CheckAlloyAbi();

std::string AbiMismatchMessage(const AbiStatus& abi);

}  // namespace t1000

#endif  // T1000_ALLOY_ABI_CHECK_H_
