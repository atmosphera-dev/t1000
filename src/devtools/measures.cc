// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/measures.h"

#include <algorithm>
#include <map>
#include <utility>

namespace t1000 {
namespace {

constexpr size_t kMostShifts = 5;
constexpr size_t kMostScripts = 10;

// The browser keeps these entries for whoever asks later. The page decides how
// long its names and addresses are, so all of them are cut here. It runs in a
// world of its own, where the page cannot give it other functions.
constexpr const char* kMeasure = R"js((() => {
  const cut = (text, most) => String(text ?? '').slice(0, most);
  const entriesOf = type => {
    const observer = new PerformanceObserver(() => {});
    observer.observe({type, buffered: true});
    const entries = observer.takeRecords();
    observer.disconnect();
    return entries;
  };
  const nameOf = node => {
    const element = node instanceof Element ? node : node?.parentElement;
    if (!element) return '';
    const get = name => Element.prototype.getAttribute.call(element, name);
    const id = get('id');
    const classes = cut(get('class'), 200).split(/\s+/).filter(Boolean);
    return cut(cut(element.localName, 50) + (id ? '#' + cut(id, 50) : '') +
        classes.slice(0, 3).map(name => '.' + name).join(''), 150);
  };
  const page = performance.getEntriesByType('navigation')[0];
  const paint = performance.getEntriesByName('first-contentful-paint')[0];
  const largest = entriesOf('largest-contentful-paint').at(-1);
  const frames = entriesOf('long-animation-frame');
  return {
    firstByte: page?.responseStart,
    ready: page?.domContentLoadedEventEnd,
    loaded: page?.loadEventEnd,
    firstPaint: paint?.startTime,
    largest: largest && {
      at: largest.startTime,
      element: nameOf(largest.element),
      url: cut(largest.url, 500),
    },
    shifts: entriesOf('layout-shift').filter(shift => !shift.hadRecentInput)
        .slice(0, 1000).map(shift => ({
          at: shift.startTime,
          score: shift.value,
          elements: [...new Set([...shift.sources]
              .map(source => nameOf(source.node)).filter(Boolean))]
              .slice(0, 3),
        })),
    blocked: frames.reduce((sum, frame) => sum + frame.blockingDuration, 0),
    scripts: frames.flatMap(frame => [...frame.scripts]).slice(0, 2000)
        .map(script => ({
          url: cut(script.sourceURL, 500),
          name: cut(script.sourceFunctionName || script.invoker, 150),
          ms: script.duration,
        })),
    elements: document.getElementsByTagName('*').length,
  };
})())js";

double NumberOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_number() ? found->get<double>() : 0;
}

std::string TextOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_string() ? found->get<std::string>()
                                                     : "";
}

Json ListOf(const Json& object, const char* name) {
  const auto found = object.find(name);
  return found != object.end() && found->is_array() ? *found : Json::array();
}

// 0 is what the browser says of something that has not happened yet.
std::optional<double> TimeOf(const Json& page, const char* name) {
  const double time = NumberOf(page, name);
  return time > 0 ? std::optional(time) : std::nullopt;
}

// In the answer to "Performance.getMetrics".
std::optional<double> MetricOf(const Json& result, const std::string& name) {
  for (const Json& metric : ListOf(result, "metrics")) {
    if (TextOf(metric, "name") == name) {
      return NumberOf(metric, "value");
    }
  }
  return std::nullopt;
}

PageMeasures ReadMeasures(const Json& page) {
  PageMeasures measures;
  measures.first_byte_ms = TimeOf(page, "firstByte");
  measures.first_paint_ms = TimeOf(page, "firstPaint");
  measures.ready_ms = TimeOf(page, "ready");
  measures.loaded_ms = TimeOf(page, "loaded");
  if (const auto largest = page.find("largest");
      largest != page.end() && largest->is_object()) {
    measures.largest_paint =
        LargestPaint{NumberOf(*largest, "at"), TextOf(*largest, "element"),
                     TextOf(*largest, "url")};
  }
  std::vector<LayoutShift> shifts;
  for (const Json& told : ListOf(page, "shifts")) {
    LayoutShift shift{NumberOf(told, "at"), NumberOf(told, "score"), {}};
    for (const Json& element : ListOf(told, "elements")) {
      if (element.is_string()) {
        shift.elements.push_back(element);
      }
    }
    shifts.push_back(std::move(shift));
  }
  measures.shift_score = ShiftScore(shifts);
  measures.shifts = WorstShifts(std::move(shifts), kMostShifts);
  std::vector<BusyScript> runs;
  for (const Json& told : ListOf(page, "scripts")) {
    runs.push_back(
        {TextOf(told, "url"), TextOf(told, "name"), NumberOf(told, "ms"), 1});
  }
  measures.blocked_ms = NumberOf(page, "blocked");
  measures.scripts = BusiestScripts(runs, kMostScripts);
  measures.elements = static_cast<size_t>(NumberOf(page, "elements"));
  return measures;
}

// Asks one thing after the other. Lives as long as it waits for an answer.
class Measurer : public std::enable_shared_from_this<Measurer> {
 public:
  using Done = std::function<void(ToolsAnswer::State, const PageMeasures&)>;

  Measurer(std::shared_ptr<ToolsChannel> channel, Done done)
      : channel_(std::move(channel)), done_(std::move(done)) {}

  void Start() {
    Ask("Page.getFrameTree", Json::object(),
        [](Measurer& self, const Json& result) {
          const Json::json_pointer id("/frameTree/frame/id");
          self.MakeWorld(result.value(id, ""));
        });
  }

 private:
  using Next = std::function<void(Measurer&, const Json&)>;

  void MakeWorld(const std::string& frame) {
    Ask("Page.createIsolatedWorld",
        {{"frameId", frame}, {"worldName", kToolsWorld}},
        [](Measurer& self, const Json& result) {
          self.Measure(result.value("executionContextId", 0));
        });
  }

  void Measure(int context) {
    Ask("Runtime.evaluate",
        {{"expression", kMeasure},
         {"contextId", context},
         {"returnByValue", true},
         {"silent", true}},
        [](Measurer& self, const Json& result) {
          const auto value = result.find("result");
          const Json page = value != result.end() && value->is_object()
                                ? value->value("value", Json())
                                : Json();
          if (!page.is_object()) {
            return self.done_(ToolsAnswer::State::kRefused, {});
          }
          self.measures_ = ReadMeasures(page);
          self.MeasureMemory();
        });
  }

  // "Runtime.getHeapUsage" would be simpler, but guests may not ask for it.
  void MeasureMemory() {
    Ask("Performance.enable", Json::object(),
        [](Measurer& self, const Json&) { self.ReadMemory(); });
  }

  void ReadMemory() {
    Ask("Performance.getMetrics", Json::object(),
        [](Measurer& self, const Json& result) {
          self.measures_.script_bytes = MetricOf(result, "JSHeapUsedSize");
          self.channel_->Call("Performance.disable", Json::object(), nullptr);
          self.done_(ToolsAnswer::State::kDone, self.measures_);
        });
  }

  void Ask(const std::string& method, Json parameters, Next next) {
    channel_->Call(method, std::move(parameters),
                   [self = shared_from_this(),
                    next = std::move(next)](const ToolsAnswer& answer) {
                     if (answer.state != ToolsAnswer::State::kDone) {
                       return self->done_(answer.state, {});
                     }
                     next(*self, answer.result);
                   });
  }

  const std::shared_ptr<ToolsChannel> channel_;
  const Done done_;
  PageMeasures measures_;
};

}  // namespace

double ShiftScore(const std::vector<LayoutShift>& shifts) {
  constexpr double kLongestPause = 1000;
  constexpr double kLongestBurst = 5000;
  double worst = 0;
  double score = 0;
  double start = 0;
  double last = 0;
  for (const LayoutShift& shift : shifts) {
    if (shift.at_ms - last >= kLongestPause ||
        shift.at_ms - start >= kLongestBurst) {
      score = 0;
      start = shift.at_ms;
    }
    last = shift.at_ms;
    score += shift.score;
    worst = std::max(worst, score);
  }
  return worst;
}

std::vector<LayoutShift> WorstShifts(std::vector<LayoutShift> shifts,
                                     size_t most) {
  std::stable_sort(shifts.begin(), shifts.end(),
                   [](const LayoutShift& one, const LayoutShift& other) {
                     return one.score > other.score;
                   });
  shifts.resize(std::min(shifts.size(), most));
  return shifts;
}

std::vector<BusyScript> BusiestScripts(const std::vector<BusyScript>& runs,
                                       size_t most) {
  std::map<std::pair<std::string, std::string>, BusyScript> functions;
  for (const BusyScript& run : runs) {
    const auto [place, is_new] =
        functions.try_emplace({run.url, run.name}, run);
    if (!is_new) {
      place->second.ms += run.ms;
      place->second.times += run.times;
    }
  }
  std::vector<BusyScript> busiest;
  for (auto& [name, script] : functions) {
    busiest.push_back(std::move(script));
  }
  std::stable_sort(busiest.begin(), busiest.end(),
                   [](const BusyScript& one, const BusyScript& other) {
                     return one.ms > other.ms;
                   });
  busiest.resize(std::min(busiest.size(), most));
  return busiest;
}

void MeasurePage(
    const std::shared_ptr<ToolsChannel>& channel,
    std::function<void(ToolsAnswer::State, const PageMeasures&)> done) {
  std::make_shared<Measurer>(channel, std::move(done))->Start();
}

}  // namespace t1000
