// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_MEASURES_H_
#define T1000_DEVTOOLS_MEASURES_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "commands/json.h"
#include "devtools/channel.h"

namespace t1000 {

// Something that was there already has moved, and not because of the user.
struct LayoutShift {
  double at_ms = 0;
  double score = 0;                   // How much of what one sees, how far.
  std::vector<std::string> elements;  // Like "div#menu.wide". A few of them.
};

// A function that kept the page from answering its user.
struct BusyScript {
  std::string url;
  std::string name;  // Of the function, or of what called it.
  double ms = 0;     // All its runs together.
  int times = 1;
  // The same for all runs of one function: what is shown of its name and
  // address can be cut.
  size_t function = 0;
};

struct LargestPaint {
  double at_ms = 0;
  std::string element;  // Empty if it is gone.
  std::string url;      // Of a picture.
};

// How a page loaded and what it costs. Times are in milliseconds since the
// browser began to load it, and missing if that has not happened yet.
struct PageMeasures {
  std::optional<double> first_byte_ms;
  std::optional<double> first_paint_ms;  // Of a text or a picture.
  std::optional<double> ready_ms;        // The document, without its pictures.
  std::optional<double> loaded_ms;
  std::optional<LargestPaint> largest_paint;

  double shift_score = 0;           // See ShiftScore().
  std::vector<LayoutShift> shifts;  // The worst ones, the worst first.

  double blocked_ms = 0;  // How long users had to wait, beyond 50 ms each time.
  std::vector<BusyScript> scripts;  // The busiest ones, the busiest first.

  std::optional<double> script_memory;  // Memory of all scripts.
  size_t elements = 0;
};

// The score by which browsers judge a page: that of the worst burst of shifts.
// A burst has less than a second between two of them and takes at most five.
double ShiftScore(const std::vector<LayoutShift>& shifts);
std::vector<LayoutShift> WorstShifts(std::vector<LayoutShift> shifts,
                                     size_t most);
// Puts the runs of each function together.
std::vector<BusyScript> BusiestScripts(const std::vector<BusyScript>& runs,
                                       size_t most);

// |done| gets the state of the answer that was missing, or kDone. Right after
// the page has painted something, that comes a little later, see below.
void MeasurePage(
    const std::shared_ptr<TaskQueue>& core,
    const std::shared_ptr<ToolsChannel>& channel,
    std::function<void(ToolsAnswer::State, const PageMeasures&)> done);

}  // namespace t1000

#endif  // T1000_DEVTOOLS_MEASURES_H_
