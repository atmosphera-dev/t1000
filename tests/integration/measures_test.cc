// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What real pages tell of their loading.
#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>

#include "session_fixture.h"

namespace t1000 {
namespace {

const std::string kAgent = InputCaller({"one", CallerKind::kAgent});

class MeasuresTest : public SessionTest {
 protected:
  void Show(const std::string& html) {
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
    server_.SetPage("/shop", "<!doctype html><title>shop</title>" + html);
    ExpectLoads(tab_, "/shop", "shop");
  }
  MeasurePageResult Measure() {
    Pending<MeasurePageResult> result;
    manager_->MeasurePage(tab_, kAgent, result.Function());
    return result.Get();
  }
  // The first ones for which |is_there| holds, or the last ones.
  template <typename Condition>
  PageMeasures MeasureUntil(Condition is_there) {
    PageMeasures measures;
    for (int i = 0; i < 100; ++i) {
      const MeasurePageResult result = Measure();
      EXPECT_FALSE(result.page_error);
      EXPECT_FALSE(result.error);
      measures = result.measures;
      if (is_there(measures)) {
        return measures;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    ADD_FAILURE() << "never there";
    return measures;
  }

  std::string session_;
  std::string tab_;
};

TEST_F(MeasuresTest, KnowsTimesAndTheLargestPaint) {
  Show(
      "<p>small</p><h1 id=big class='wide loud' style='font-size:90px'>"
      "Everything must go today</h1>");
  const PageMeasures measures = MeasureUntil([](const PageMeasures& found) {
    return found.loaded_ms && found.largest_paint;
  });
  ASSERT_TRUE(measures.first_byte_ms && measures.ready_ms &&
              measures.loaded_ms && measures.first_paint_ms);
  EXPECT_LE(*measures.first_byte_ms, *measures.ready_ms);
  EXPECT_LE(*measures.ready_ms, *measures.loaded_ms);
  EXPECT_LE(*measures.first_paint_ms, measures.largest_paint->at_ms);
  EXPECT_EQ(measures.largest_paint->element, "h1#big.wide.loud");
  EXPECT_EQ(measures.shift_score, 0);
  EXPECT_GT(measures.script_memory.value_or(0), 10000);
  EXPECT_EQ(measures.elements, 6u);  // html, head, title, body, p, h1.
}

TEST_F(MeasuresTest, FindsWhatJumpsAndWhatIsBusy) {
  Show(R"html(
<div id=above></div><div id=text style="height:300px;background:red">Text</div>
<script>
// The page may not change what is measured.
performance.getEntriesByType = () => [];
window.PerformanceObserver = null;
function work() {
  const end = performance.now() + 200;
  while (performance.now() < end) {}
}
requestAnimationFrame(() => requestAnimationFrame(() => setTimeout(() => {
  document.getElementById('above').style.height = '200px';
  setTimeout(work);
}, 100)));
</script>)html");
  const PageMeasures measures = MeasureUntil([](const PageMeasures& found) {
    return found.shift_score > 0 && !found.scripts.empty();
  });
  ASSERT_FALSE(measures.shifts.empty());
  EXPECT_EQ(measures.shifts[0].elements.at(0), "div#text");
  EXPECT_GT(measures.blocked_ms, 50);
  ASSERT_FALSE(measures.scripts.empty());
  EXPECT_EQ(measures.scripts[0].name, "work");
  EXPECT_TRUE(measures.scripts[0].url.ends_with("/shop"))
      << measures.scripts[0].url;
  EXPECT_GE(measures.scripts[0].ms, 190);
}

}  // namespace
}  // namespace t1000
