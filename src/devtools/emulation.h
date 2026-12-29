// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_EMULATION_H_
#define T1000_DEVTOOLS_EMULATION_H_

#include <functional>
#include <memory>
#include <string>

#include "devtools/channel.h"

namespace t1000 {

// What a tab pretends about its user and their machine, to try a page. Its size
// is not among it, see EngineSession::ResizeView().
struct Emulation {
  enum class ColorScheme { kAsIs, kLight, kDark };
  // kSlow is a phone in a bad place, as other tools for web pages have it:
  // 1.4 Mbit/s down, 0.7 up, and more than half a second for each answer.
  enum class Network { kAsIs, kSlow, kOffline };

  ColorScheme color_scheme = ColorScheme::kAsIs;
  bool reduced_motion = false;
  bool touch = false;  // The page finds a touch screen. Clicks stay clicks.
  Network network = Network::kAsIs;
  // What pages find when they ask for the user's language, like "de-DE". Empty:
  // as it is, also below.
  std::string language;
  // How pages write dates and numbers, like "de-DE", and the time zone they
  // find, like "Europe/Berlin". Chromium knows which there are. It has them for
  // a whole renderer, so another tab of the same site can see them, too.
  std::string locale{};
  std::string timezone{};

  bool operator==(const Emulation&) const = default;
};

enum class EmulationProblem {
  kNone,
  kBadLanguage,  // This is no name of a language.
  kRefused,      // By the browser.
  kEnded,        // See ToolsAnswer.
};

struct EmulationEnd {
  EmulationProblem problem = EmulationProblem::kNone;
  std::string reason{};  // The browser's own words if it has refused.
};

// Whether |text| has the form "de" or "de-DE". Browsers take anything.
bool IsLanguage(const std::string& text);

// Makes the page pretend |wanted|, and nothing else. Calls |done| once the page
// does. If there is a problem, only a part of it may be in force. |in_force|
// has what the page pretends, and is kept so by each answer of the browser.
void Emulate(const std::shared_ptr<ToolsChannel>& channel,
             const Emulation& wanted,
             const std::shared_ptr<Emulation>& in_force,
             std::function<void(const EmulationEnd&)> done);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_EMULATION_H_
