// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

#include "alloy/abi_check.h"
#include "api/access.h"
#include "api/viewer_link.h"
#include "check/guest_check.h"
#include "check/report.h"
#include "check/result.h"
#include "cli/arguments.h"
#include "cli/exit_codes.h"
#include "serve/serve.h"

namespace {

int PrintVersion(const t1000::AbiStatus& abi) {
  if (!abi.matches) {
    std::cerr << "t1000: " << t1000::AbiMismatchMessage(abi) << "\n";
    return t1000::kExitWrongAlloyBuild;
  }
  std::cout << "t1000 " << T1000_VERSION << "\n";
  return t1000::kExitOk;
}

int RunCheck(const t1000::Arguments& arguments, const t1000::AbiStatus& abi) {
  const t1000::UsualSettings settings = t1000::FindUsualSettings();
  t1000::GuestCheckResult result = t1000::RunGuestCheck(
      arguments.check, abi, settings.lists, settings.cards);
  result.no_recording = settings.no_recording;
  std::cout << (arguments.json ? t1000::JsonReport(result)
                               : t1000::TextReport(result));
  return t1000::ExitCodeFor(result);
}

// The link has the token, so it goes nowhere else.
int PrintViewerLink() {
  const t1000::FoundViewerLink found = t1000::FindViewerLink(
      t1000::RuntimeDirectory(std::getenv("XDG_RUNTIME_DIR"), geteuid()));
  if (!found.error.empty()) {
    std::cerr << "t1000: " << found.error << "\n";
    return t1000::kExitNotStarted;
  }
  std::cout << found.link << "\n";
  return t1000::kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> words(argv + std::min(argc, 1),
                                            argv + argc);
  const t1000::ParsedArguments parsed = t1000::ParseArguments(words);
  if (!parsed.arguments) {
    std::cerr << "t1000: " << parsed.error << "\n" << t1000::UsageText();
    return t1000::kExitWrongArguments;
  }
  const t1000::AbiStatus abi = t1000::CheckAlloyAbi();
  switch (parsed.arguments->command) {
    case t1000::Command::kVersion:
      return PrintVersion(abi);
    case t1000::Command::kCheck:
      return RunCheck(*parsed.arguments, abi);
    case t1000::Command::kServe:
      return t1000::Serve(parsed.arguments->serve, abi);
    case t1000::Command::kViewer:
      return PrintViewerLink();
  }
  return t1000::kExitWrongArguments;
}
