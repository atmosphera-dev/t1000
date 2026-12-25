// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <iostream>
#include <string_view>

#include "alloy/abi_check.h"

int main(int argc, char** argv) {
  if (argc != 2 || std::string_view(argv[1]) != "--version") {
    std::cerr << "usage: t1000 --version\n";
    return 2;
  }
  const t1000::AbiStatus abi = t1000::CheckAlloyAbi();
  if (!abi.matches) {
    std::cerr << "t1000: " << t1000::AbiMismatchMessage(abi) << "\n";
    return 3;
  }
  std::cout << "t1000 " << T1000_VERSION << "\n";
  return 0;
}
