// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "alloy/abi_check.h"

#include <cstring>

#include "include/cef_api_hash.h"

namespace t1000 {

bool AbiMatches(const char* actual, const char* expected) {
  return actual && expected && std::strcmp(actual, expected) == 0;
}

AbiStatus MakeAbiStatus(const char* actual, const char* expected) {
  AbiStatus abi;
  abi.matches = AbiMatches(actual, expected);
  abi.actual = actual ? actual : "";
  abi.expected = expected ? expected : "";
  return abi;
}

AbiStatus CheckAlloyAbi() {
  return MakeAbiStatus(cef_api_hash(CEF_API_VERSION, 0), CEF_API_HASH_PLATFORM);
}

std::string AbiMismatchMessage(const AbiStatus& abi) {
  return "Wrong Alloy build: libcef.so has API hash " +
         (abi.actual.empty() ? std::string("(none)") : abi.actual) +
         ", but T1000 was built for " + abi.expected + ".";
}

}  // namespace t1000
