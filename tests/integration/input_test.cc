// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Input into real pages, which write down what they saw in their title.
#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include "notices.h"
#include "print_files.h"
#include "print_input.h"
#include "session_fixture.h"

namespace t1000 {
namespace {

const Caller kPerson{"Ann", CallerKind::kPerson};
const std::string kAgent = InputCaller({"one", CallerKind::kAgent});

// A page whose title is what |body| logs, with "|" between.
std::string LoggingPage(const std::string& body) {
  return "<!doctype html><title>ready</title><style>body{margin:0}</style>"
         "<script>let seen=[];function log(text){seen.push(text);"
         "document.title=seen.join('|')}</script>" +
         body;
}

class InputTest : public SessionTest {
 protected:
  // Opens a session with one tab that shows |html|. The rest of a test has no
  // use without it.
  void Show(const std::string& html) {
    session_ = OpenSession();
    ASSERT_NE(session_, "");
    tab_ = OpenTab(session_);
    server_.SetPage("/input", html);
    ExpectLoads(tab_, "/input", "ready");
  }

  std::string ReadPage(const std::string& root = "") {
    Pending<ReadPageResult> result;
    ReadPageOptions options;
    options.root = root;
    manager_->ReadPage(tab_, options, result.Function());
    return result.Get().text;
  }

  // The reference on the line of a page's text that has |start| in it, or "".
  static std::string RefIn(const std::string& page, const std::string& start) {
    const size_t line = page.find("- " + start);
    if (line == std::string::npos) {
      return "";
    }
    const size_t ref = page.find("[ref=", line);
    return ref < page.find('\n', line)
               ? page.substr(ref + 5, page.find(']', ref) - ref - 5)
               : "";
  }

  std::string RefOf(const std::string& start) {
    const std::string page = ReadPage();
    const std::string ref = RefIn(page, start);
    EXPECT_NE(ref, "") << start << " in:\n" << page;
    return ref;
  }

  InputResult Act(const std::string& ref,
                  ElementAction action,
                  const std::string& value = "") {
    Pending<InputResult> result;
    manager_->ActOnElement(tab_, "agent", {ref, action, value, {}},
                           result.Function());
    return result.Get();
  }

  Pending<InputResult> StartSending(const TabInput& input,
                                    const std::string& caller = "agent") {
    Pending<InputResult> result;
    manager_->SendInput(tab_, caller, input, result.Function());
    return result;
  }

  InputResult Send(const TabInput& input) { return StartSending(input).Get(); }

  static void ExpectOk(const InputResult& result) {
    EXPECT_FALSE(result.error) << testing::PrintToString(result);
  }

  std::string Title() {
    for (const SessionInfo& session : List()) {
      for (const TabInfo& tab : session.tabs) {
        if (tab.tab == tab_) {
          return tab.title;
        }
      }
    }
    return "";
  }

  // Waits until the page has written this down, and nothing else.
  void ExpectLog(const std::string& log) {
    WaitUntil([&] { return Title() == log; });
    EXPECT_EQ(Title(), log);
  }

  static bool WaitUntil(const std::function<bool()>& condition) {
    const auto deadline = std::chrono::steady_clock::now() + kPatience;
    while (!condition()) {
      if (std::chrono::steady_clock::now() > deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
  }

  std::string session_;
  std::string tab_;
};

TEST_F(InputTest, PressesAndOpensAndSteps) {
  Show(LoggingPage(R"html(
<button onclick="log('pressed '+navigator.userActivation.isActive)">Save</button>
<input type=checkbox aria-label=Agree onchange="log('agree '+checked)">
<input type=range aria-label=Volume min=0 max=10 value=5
  onchange="log('volume '+value)">
<details ontoggle="log('open '+open)"><summary>More</summary>Inside</details>
<button disabled onclick="log('wrong')">Never</button>)html"));
  ExpectOk(Act(RefOf("button \"Save\""), ElementAction::kPress));
  ExpectLog("pressed true");
  ExpectOk(Act(RefOf("checkbox \"Agree\""), ElementAction::kPress));
  ExpectLog("pressed true|agree true");
  const std::string volume = RefOf("slider \"Volume\"");
  ExpectOk(Act(volume, ElementAction::kIncrement));
  ExpectLog("pressed true|agree true|volume 6");
  ExpectOk(Act(volume, ElementAction::kDecrement));
  ExpectLog("pressed true|agree true|volume 6|volume 5");
  const std::string more = RefOf("button \"More\"");
  ExpectOk(Act(more, ElementAction::kCollapse));  // It is closed already.
  ExpectOk(Act(more, ElementAction::kExpand));
  const std::string opened =
      "pressed true|agree true|volume 6|volume 5|open true";
  ExpectLog(opened);
  EXPECT_TRUE(WaitUntil(
      [&] { return ReadPage().find("Inside") != std::string::npos; }));
  ExpectOk(Act(more, ElementAction::kExpand));
  ExpectOk(Act(more, ElementAction::kCollapse));
  ExpectLog(opened + "|open false");
  EXPECT_EQ(Act(RefOf("button \"Never\""), ElementAction::kPress).error,
            InputError::kUnsupported);
}

TEST_F(InputTest, FillsAndSelectsAField) {
  Show(LoggingPage(R"html(
<input aria-label=Name value=old onfocus="log('focus')"
  oninput="log(value)" onselect="log(selectionStart+'-'+selectionEnd)">)html"));
  const std::string name = RefOf("textbox \"Name\"");
  ExpectOk(Act(name, ElementAction::kFocus));
  ExpectLog("focus");
  ExpectOk(Act(name, ElementAction::kSetValue, "\u05e9\u20ac\U0001F600"));
  ExpectLog("focus|\u05e9\u20ac\U0001F600");
  ExpectOk(Act(name, ElementAction::kSelectText));
  ExpectLog("focus|\u05e9\u20ac\U0001F600|0-4");
  ExpectOk(Send(TypeText{"x"}));
  ExpectLog("focus|\u05e9\u20ac\U0001F600|0-4|x");
}

TEST_F(InputTest, SelectsAPartOfAText) {
  Show(LoggingPage(R"html(<input aria-label=Name value="abb c"
  oninput="log(value)" onselect="log(selectionStart+'-'+selectionEnd)">)html"));
  const std::string name = RefOf("textbox \"Name\"");
  Pending<InputResult> selected;
  manager_->ActOnElement(
      tab_, "agent", {name, ElementAction::kSelectText, "", TextRange{1, 3}},
      selected.Function());
  ExpectOk(selected.Get());
  ExpectLog("1-3");
  ExpectOk(Send(TypeText{"x"}));
  ExpectLog("1-3|ax c");
}

TEST_F(InputTest, TypesTextAndKeys) {
  Show(LoggingPage(R"html(
<textarea aria-label=Note autofocus></textarea>
<script>const note=document.querySelector('textarea');
onkeydown=event=>{if(event.key.length>1)log(event.key+
  (event.ctrlKey?' ctrl':'')+(event.shiftKey?' shift':''))};
note.oninput=()=>log(JSON.stringify(note.value));</script>)html"));
  ExpectOk(Act(RefOf("textbox \"Note\""), ElementAction::kFocus));
  ExpectOk(
      Send(TypeText{"\u0416 \u6f22\u5b57 \u05e9 \U0001F468\u200D\U0001F469"}));
  const std::string text =
      "\"\u0416 \u6f22\u5b57 \u05e9 \U0001F468\u200D\U0001F469";
  ExpectLog(text + "\"");
  ExpectOk(Send(PressKeys{"Enter"}));
  ExpectOk(Send(PressKeys{"B"}));
  ExpectLog(text + "\"|Enter|" + text + "\\n\"|Shift shift|" + text + "\\nB\"");
  ExpectOk(Send(PressKeys{"Control+a"}));
  ExpectOk(Send(PressKeys{"Delete"}));
  ExpectLog(text + "\"|Enter|" + text + "\\n\"|Shift shift|" + text +
            "\\nB\"|Control ctrl|Delete|\"\"");
}

// A page whose keys and buttons take their time, so that anything which goes
// another way overtakes them.
std::string SlowPage(const std::string& body) {
  return LoggingPage(R"html(<body><script>
function slow(){const end=performance.now()+40;while(performance.now()<end);}
addEventListener('keydown',slow);addEventListener('pointerdown',slow);
</script>)html" + body);
}

TEST_F(InputTest, AnAgentPressesOnceThePageHasWhatItSentBefore) {
  Show(SlowPage(R"html(<input aria-label=Name>
<div style="position:absolute;top:300px;width:200px;height:200px"></div>
<button style="position:absolute;top:100px">Send</button>
<script>const box=document.querySelector('input');let clicks=0;
document.querySelector('div').onclick=()=>++clicks;
document.querySelector('button').onclick=()=>{
log(box.value+clicks);box.value='';clicks=0;box.focus()};</script>)html"));
  ExpectOk(Act(RefOf("textbox \"Name\""), ElementAction::kFocus));
  const std::string button = RefOf("button \"Send\"");
  std::string log;
  const auto press_and_expect = [&](const std::string& entry) {
    ExpectOk(Act(button, ElementAction::kPress));
    log += (log.empty() ? "" : "|") + entry;
    ExpectLog(log);
  };
  for (int round = 0; round < 3; ++round) {
    for (const char* key : {"a", "b", "c"}) {
      ExpectOk(StartSending(PressKeys{key}, kAgent).Get());
    }
    press_and_expect("abc0");
    ExpectOk(StartSending(PressKeys{"a"}, kAgent).Get());
    ExpectOk(StartSending(TypeText{"a \u00e4"}, kAgent).Get());
    press_and_expect("aa \u00e40");
    ExpectOk(StartSending(ClickAt{{100, 400}}, kAgent).Get());
    ExpectOk(StartSending(ClickAt{{100, 400}}, kAgent).Get());
    press_and_expect("2");
    ASSERT_FALSE(HasFailure());
  }
}

// Without the wait a few of a hundred rounds go wrong, so it takes many.
TEST_F(InputTest, AnAgentPressesOnceThePageHasTheText) {
  Show(LoggingPage(R"html(<input aria-label=Name><button>Send</button>
<script>const box=document.querySelector('input');let rounds=0,wrong=0;
document.querySelector('button').onclick=()=>{++rounds;
if(box.value!='abc')++wrong;box.value='';box.focus();
document.title=rounds+' rounds, '+wrong+' wrong'};</script>)html"));
  ExpectOk(Act(RefOf("textbox \"Name\""), ElementAction::kFocus));
  const std::string button = RefOf("button \"Send\"");
  for (int round = 1; round <= 200; ++round) {
    ExpectOk(StartSending(TypeText{"abc"}, kAgent).Get());
    ExpectOk(Act(button, ElementAction::kPress));
    ExpectLog(std::to_string(round) + " rounds, 0 wrong");
    ASSERT_FALSE(HasFailure());
  }
}

// The other way round.
TEST_F(InputTest, AnAgentTypesOnceThePageHasBeenPressedAndFocused) {
  Show(LoggingPage(R"html(<input aria-label=Name><button>Send</button>
<button>Next</button>
<script>const box=document.querySelector('input');let rounds=0;
const [send,next]=document.querySelectorAll('button');
send.onclick=()=>{document.title=++rounds+box.value;box.value=''};
next.onclick=()=>box.focus();</script>)html"));
  const std::string name = RefOf("textbox \"Name\"");
  const std::string send = RefOf("button \"Send\"");
  const std::string next = RefOf("button \"Next\"");
  for (int round = 1; round <= 60; ++round) {
    // Where the focus is by itself, or where the page puts it.
    ExpectOk(round % 2 == 0 ? Act(next, ElementAction::kPress)
                            : Act(name, ElementAction::kFocus));
    ExpectOk(StartSending(PressKeys{"a"}, kAgent).Get());
    ExpectOk(StartSending(TypeText{"bc"}, kAgent).Get());
    ExpectOk(Act(send, ElementAction::kPress));
    ExpectLog(std::to_string(round) + "abc");
    ASSERT_FALSE(HasFailure());
  }
}

TEST_F(InputTest, AnAgentPressesOnceAFrameHasWhatItSentBefore) {
  Show(SlowPage(R"html(<iframe srcdoc="<input aria-label=Name>
<script>onkeydown=()=>parent.slow()</script>"></iframe><button>Send</button>
<script>document.querySelector('button').onclick=()=>
log(frames[0].document.querySelector('input').value)</script>)html"));
  ExpectOk(Act(RefOf("textbox \"Name\""), ElementAction::kFocus));
  const std::string button = RefOf("button \"Send\"");
  for (const char* key : {"a", "b", "c"}) {
    ExpectOk(StartSending(PressKeys{key}, kAgent).Get());
  }
  ExpectOk(Act(button, ElementAction::kPress));
  ExpectLog("abc");
}

// Nobody can look into such a frame, so there the order is not certain. But
// everything arrives.
TEST_F(InputTest, AnAgentPressesAfterItTypedInAFrameOfAnotherSite) {
  server_.SetPage("/inner",
                  "<input aria-label=Name oninput=\"parent.postMessage("
                  "value,'*')\">");
  Show(SlowPage("<iframe src=" + server_.UrlOfOtherSite("/inner") +
                "></iframe><button onclick=\"log('pressed')\">Send</button>"
                "<script>onmessage=event=>log(event.data)</script>"));
  ExpectOk(Act(RefOf("textbox \"Name\""), ElementAction::kFocus));
  const std::string button = RefOf("button \"Send\"");
  ExpectOk(StartSending(TypeText{"a"}, kAgent).Get());
  ExpectOk(Act(button, ElementAction::kPress));
  EXPECT_TRUE(WaitUntil([&] {
    return Title() == "a|pressed" || Title() == "pressed|a";
  })) << Title();
}

TEST_F(InputTest, HoldsKeysAsAPersonDoes) {
  Show(LoggingPage(R"html(<input aria-label=Name autofocus oninput="log(value)"
onkeydown="if(event.ctrlKey&&key(event)=='a')log('all')">
<script>const key=event=>event.key.toLowerCase();</script>)html"));
  ExpectOk(Act(RefOf("textbox \"Name\""), ElementAction::kFocus));
  ExpectOk(Send(PressKeys{"Shift", KeyStroke::kDown}));
  ExpectOk(Send(PressKeys{"a"}));
  ExpectOk(Send(PressKeys{"1"}));
  ExpectOk(Send(PressKeys{"Shift", KeyStroke::kUp}));
  ExpectOk(Send(PressKeys{"b"}));
  ExpectLog("A|A!|A!b");
  ExpectOk(Send(PressKeys{"Control", KeyStroke::kDown}));
  ExpectOk(Send(PressKeys{"a"}));
  ExpectOk(Send(PressKeys{"Control", KeyStroke::kUp}));
  ExpectOk(Send(PressKeys{"c"}));
  ExpectLog("A|A!|A!b|all|c");
}

TEST_F(InputTest, PointsClicksDragsAndTurnsTheWheel) {
  Show(LoggingPage(R"html(<div style="height:3000px"></div><script>
let moves=0;const at=event=>event.clientX+','+event.clientY;
onmousemove=event=>{moves+=event.buttons};
onmousedown=event=>log('down '+at(event)+' '+event.button+' '+event.detail+
  (event.shiftKey?' shift':''));
onmouseup=event=>log('up '+at(event)+(moves>0?' dragged':''));
ondblclick=()=>log('double');oncontextmenu=()=>log('menu');
onscroll=()=>{if(scrollY==300)log('scrolled')};</script>)html"));
  ClickAt click;
  click.point = {10, 20};
  click.held = "Shift";
  ExpectOk(Send(click));
  std::string log = "down 10,20 0 1 shift|up 10,20";
  ExpectLog(log);
  click.held = "";
  click.button = MouseButton::kRight;
  ExpectOk(Send(click));
  log += "|down 10,20 2 1|menu|up 10,20";
  EXPECT_TRUE(WaitUntil([&] {
    const std::string title = Title();
    return title == log || title ==
                               "down 10,20 0 1 shift|up 10,20|"
                               "down 10,20 2 1|up 10,20|menu";
  })) << Title();
  log = Title();
  ExpectOk(Send(TurnWheel{{10, 20}, 0, 300, ""}));
  log += "|scrolled";
  ExpectLog(log);
  ExpectOk(Send(DragFromTo{{10, 20}, {110, 220}}));
  log += "|down 10,20 0 1|up 110,220 dragged";
  ExpectLog(log);
}

TEST_F(InputTest, DoubleClicksAndPointsAtAnElementFarAway) {
  Show(LoggingPage(R"html(<div style="height:3000px"></div>
<button onmouseenter="log('over')" ondblclick="log('double')">Far</button>
<div style="height:3000px"></div>)html"));
  const std::string far = RefOf("button \"Far\"");
  ExpectOk(Act(far, ElementAction::kHover));
  ExpectLog("over");
  ExpectOk(Act(far, ElementAction::kDoubleClick));
  ExpectLog("over|double");
}

TEST_F(InputTest, ScrollsWhereAPageChoosesThePlace) {
  Show(LoggingPage(R"html(<style>section{height:100vh}</style>
<section></section><section></section><section></section>
<section><button onmouseenter="log('over '+scrollY/innerHeight)">Third</button>
</section><section></section>
<script>onscroll=()=>{
const at=Math.round(scrollY/innerHeight)*innerHeight;
if(scrollY!=at)scrollTo(0,at)};</script>)html"));
  ExpectOk(Act(RefOf("button \"Third\""), ElementAction::kHover));
  ExpectLog("over 3");
}

TEST_F(InputTest, ScrollsThroughBoxesAndFrames) {
  server_.SetPage("/inside", R"html(<!doctype html>
<div style="height:2000px"></div>
<button onclick="parent.log('inside')">Deep</button>)html");
  Show(LoggingPage(R"html(<style>html{scroll-behavior:smooth}</style>
<div style="height:1500px"></div>
<div style="height:300px;width:300px;overflow:auto">
<div style="height:900px;width:900px"></div>
<iframe src=/inside title=Frame style="margin-left:700px;height:150px"></iframe>
</div><div style="height:3000px"></div>
<script>onclick=()=>log('outside')</script>)html"));
  const std::string deep = RefOf("button \"Deep\"");
  ExpectOk(Act(deep, ElementAction::kScrollIntoView));
  Pending<LocateResult> located;
  manager_->LocateElement(tab_, deep, located.Function());
  const LocateResult place = located.Get();
  ASSERT_TRUE(place.in_view);
  ExpectOk(Send(ClickAt{
      {static_cast<int>(place.in_view->x + place.in_view->width / 2),
       static_cast<int>(place.in_view->y + place.in_view->height / 2)}}));
  ExpectLog("inside");
}

// The engine describes only the frames that have changed.
TEST_F(InputTest, KeepsTheFramesAroundOneThatChanges) {
  server_.SetPage("/changing", R"html(<!doctype html>
<button onclick="textContent='Changed'">Change</button>)html");
  server_.SetPage("/outer", R"html(<!doctype html>
<button>Middle</button><iframe src=/inner title=Inner></iframe>)html");
  server_.SetPage("/inner", R"html(<!doctype html>
<button onclick="top.log('inner')">Deep</button>)html");
  Show(LoggingPage(R"html(<button>Top</button>
<iframe src=/changing title=First></iframe>
<iframe src=/outer title=Second style="height:300px"></iframe>)html"));
  const std::string before = ReadPage();
  const std::string change = RefIn(before, "button \"Change\"");
  const std::string deep = RefIn(before, "button \"Deep\"");
  ASSERT_NE(deep, "") << before;
  ExpectOk(Act(change, ElementAction::kPress));
  std::string expected = before;
  const std::string name = "button \"Change\"";
  expected.replace(expected.find(name), name.size(), "button \"Changed\"");
  // Only it has the focus now.
  const std::string ref = "[ref=" + change + "]";
  expected.insert(expected.find(ref) + ref.size(), " [focused]");
  WaitUntil([&] { return ReadPage() == expected; });
  EXPECT_EQ(ReadPage(), expected);
  ExpectOk(Act(deep, ElementAction::kClick));
  ExpectLog("inner");
}

TEST_F(InputTest, ChoosesInADropDownListAndKeepsReferences) {
  Show(LoggingPage(R"html(
<select aria-label=Size oninput="log('input '+value)"
  onchange="log('change '+value)"><option>S<option>M<option>L</select>
<button onclick="log('saved')">Save</button>)html"));
  const std::string page = ReadPage();
  const std::string size = RefIn(page, "combobox \"Size\"");
  const std::string save = RefIn(page, "button \"Save\"");
  ASSERT_NE(size, "") << page;
  const std::string options = ReadPage(size);
  const std::string medium = RefIn(options, "option \"M\"");
  const std::string large = RefIn(options, "option \"L\"");
  ASSERT_NE(medium, "") << options;
  ExpectOk(Act(medium, ElementAction::kPress));
  ExpectLog("input M|change M");

  ExpectOk(Act(size, ElementAction::kExpand));
  EXPECT_TRUE(WaitUntil([&] {
    return LatestPicture(tab_).picture.drop_down != nullptr;
  })) << "the list is open";
  EXPECT_EQ(RefIn(ReadPage(), "button \"Save\""), save);
  ExpectOk(Act(large, ElementAction::kPress));
  ExpectLog("input M|change M|input L|change L");
  EXPECT_TRUE(WaitUntil([&] {
    return LatestPicture(tab_).picture.drop_down == nullptr;
  })) << "the list is closed again";
  EXPECT_EQ(RefIn(ReadPage(), "combobox \"Size\""), size);
  ExpectOk(Act(save, ElementAction::kPress));
  ExpectLog("input M|change M|input L|change L|saved");
}

TEST_F(InputTest, SetsTheValueOfAList) {
  Show(LoggingPage(R"html(
<select aria-label=Size oninput="log('input '+value)"
  onchange="log('change '+value)"><option value=s>Small
  <optgroup label=More>
  <option value=m>Medium <option value=l>Large</optgroup></select>
<select aria-label=Colors size=3 onchange="log('color '+value)">
  <option value=r>Red<option value=g>Green</select>
<div role=listbox aria-label=Fruit><div role=option tabindex=0
  onclick="log('apple')">Apple</div></div>)html"));
  const auto set = [this](const std::string& name, const std::string& value) {
    return Act(RefOf(name), ElementAction::kSetValue, value);
  };
  ExpectOk(set("combobox \"Size\"", "Medium"));
  ExpectLog("input m|change m");
  ExpectOk(set("combobox \"Size\"", "l"));
  ExpectLog("input m|change m|input l|change l");
  ExpectOk(set("listbox \"Colors\"", "Green"));
  ExpectLog("input m|change m|input l|change l|color g");
  ExpectOk(set("listbox \"Colors\"", "r"));
  ExpectLog("input m|change m|input l|change l|color g|color r");
  ExpectOk(set("listbox \"Fruit\"", "Apple"));
  ExpectLog("input m|change m|input l|change l|color g|color r|apple");
  const InputResult none = set("combobox \"Size\"", "Tiny");
  EXPECT_EQ(none.error, InputError::kUnknownOption);
  EXPECT_EQ(none.detail,
            "There is no option \"Tiny\" in it. It has: \"Small\", \"Medium\", "
            "\"Large\".");
  EXPECT_EQ(LatestPicture(tab_).picture.drop_down, nullptr);
}

TEST_F(InputTest, AddsToAListThatTakesSeveral) {
  Show(LoggingPage(R"html(
<select multiple aria-label=Colors
  onchange="log([...selectedOptions].map(it=>it.value).join('+'))">
  <option value=r>Red<option value=g>Green<option value=b>Blue</select>)html"));
  const std::string list = RefOf("listbox \"Colors\"");
  const auto set = [&](const std::string& value) {
    ExpectOk(Act(list, ElementAction::kSetValue, value));
  };
  set("Red");
  // At once, so what the page's description says is older.
  set("Red");
  set("r");
  set("Blue");
  set("Red");
  ExpectLog("r|r+b");
}

TEST_F(InputTest, KnowsOptionsOfAnotherSiteByTheirText) {
  server_.SetPage(
      "/size",
      LoggingPage(
          "<select aria-label=Size><option value=s>Small<option value=m>Medium"
          "</select>"));
  Show(LoggingPage("<iframe src=" + server_.UrlOfOtherSite("/size") +
                   "></iframe>"));
  const std::string list = RefOf("combobox \"Size\"");
  ExpectOk(Act(list, ElementAction::kSetValue, "Medium"));
  EXPECT_TRUE(WaitUntil(
      [&] { return ReadPage().find("\"Medium\"") != std::string::npos; }));
  const InputResult by_value = Act(list, ElementAction::kSetValue, "s");
  EXPECT_EQ(by_value.error, InputError::kUnknownOption);
  EXPECT_NE(by_value.detail.find("only by its text"), std::string::npos)
      << by_value.detail;
}

TEST_F(InputTest, ClicksOnAnOpenList) {
  Show(LoggingPage(
      R"html(<select aria-label=Size style="position:absolute;left:50px;
top:50px;width:100px;height:20px" onchange="log('change '+value)">
<option>S<option>M<option>L</select>)html"));
  ExpectOk(Send(ClickAt{{100, 60}}));
  FeedPicture picture;
  ASSERT_TRUE(WaitUntil([&] {
    picture = LatestPicture(tab_).picture;
    return picture.drop_down != nullptr;
  }));
  const ViewRect& list = picture.drop_down_bounds;
  ExpectOk(Send(ClickAt{{list.x + list.width / 2, list.y + list.height - 5}}));
  ExpectLog("change L");
}

TEST_F(InputTest, KeepsReferencesWhenTheTabIsResized) {
  Show(LoggingPage(R"html(<script>onresize=()=>log(innerWidth+'x'+innerHeight)
</script><button onclick="log('saved')">Save</button>)html"));
  const std::string save = RefOf("button \"Save\"");
  Pending<ResizeTabResult> resized;
  manager_->ResizeTab(tab_, {640, 480}, resized.Function());
  EXPECT_FALSE(resized.Get().error);
  ExpectOk(Act(save, ElementAction::kPress));
  ExpectLog("640x480|saved");
  EXPECT_EQ(RefOf("button \"Save\""), save);
}

TEST_F(InputTest, TwoCallersDoNotGetIntoEachOthersWay) {
  Show(
      LoggingPage(R"html(<textarea aria-label=Note autofocus></textarea><script>
const note=document.querySelector('textarea');
const show=()=>{document.title=note.value};note.oninput=show;</script>)html"));
  ExpectOk(Act(RefOf("textbox \"Note\""), ElementAction::kFocus));
  std::vector<Pending<InputResult>> results;
  std::string text;
  for (int i = 0; i < 20; ++i) {
    results.push_back(StartSending(TypeText{"one "}, "a"));
    results.push_back(StartSending(PressKeys{"Shift+x"}, "b"));
    results.push_back(StartSending(PressKeys{"y"}, "a"));
    text += "one Xy";
  }
  for (Pending<InputResult>& result : results) {
    ExpectOk(result.Get());
  }
  ExpectLog(text);
}

TEST_F(InputTest, APageMayLeaveDuringAClick) {
  Show(LoggingPage(R"html(<style>body{height:100vh}</style>
<script>onmousedown=()=>{location='/page/next'};</script>)html"));
  const InputResult result = Send(ClickAt{{10, 20}});
  if (result.error) {
    EXPECT_EQ(result.error, InputError::kPageChanged);
  }
  ExpectLog("next");
  // Nothing is stuck.
  ExpectOk(Send(ClickAt{{10, 20}}));
}

TEST_F(InputTest, ALinkLeadsToAPageThatTakesInputAtOnce) {
  server_.SetPage("/second",
                  LoggingPage(R"html(<style>body{height:100vh}</style>
<script>onclick=()=>log('clicked')</script>)html"));
  Show(LoggingPage("<a href=/second>Next</a>"));
  ExpectOk(Act(RefOf("link \"Next\""), ElementAction::kPress));
  ExpectLog("ready");
  ASSERT_TRUE(
      WaitUntil([&] { return ReadPage().find("Next") == std::string::npos; }));
  ExpectOk(Send(ClickAt{{10, 20}}));
  ExpectLog("clicked");
}

// The wheel turned on the page before must not swallow that of the next one.
TEST_F(InputTest, TheWheelTurnsRightAfterEveryPage) {
  const std::string page = LoggingPage(R"html(<div style="height:3000px"></div>
<script>onscroll=()=>{if(scrollY==300)log('scrolled')};</script>)html");
  Show(page);
  for (int i = 0; i < 5; ++i) {
    SCOPED_TRACE(i);
    ExpectOk(Send(TurnWheel{{10, 20}, 0, 300, ""}));
    ExpectLog("scrolled");
    const std::string next = "/next" + std::to_string(i);
    server_.SetPage(next, page);
    ExpectLoads(tab_, next, "ready");
  }
}

// The first click opens something over the element, so the second one hits
// that.
TEST_F(InputTest, TellsOfBothHalvesOfADoubleClickButOfNoLaterOne) {
  Show(LoggingPage(R"html(<style>
#cover{position:fixed;inset:0;background:#ccc}</style>
<button onclick="cover.hidden=false">Save</button>
<div id=cover hidden>Saved</div>)html"));
  const std::string agent = InputCaller({"one", CallerKind::kAgent});
  Pending<InputResult> acted;
  manager_->ActOnElement(
      tab_, agent,
      {RefOf("button \"Save\""), ElementAction::kDoubleClick, "", {}},
      acted.Function());
  // This one waits behind it, and belongs to somebody else.
  Pending<InputResult> later = StartSending(ClickAt{{10, 10}});
  const InputResult result = acted.Get();
  ASSERT_TRUE(result.hits);
  ASSERT_EQ(result.hits->clicks.size(), 2u);
  EXPECT_TRUE(result.hits->clicks[0].is_meant);
  EXPECT_FALSE(result.hits->clicks[1].is_meant);
  EXPECT_NE(result.hits->clicks[1].name.find("cover"), std::string::npos);
  ExpectOk(later.Get());
}

// Alloy's own action for this stops at the edge, which is under the bar.
TEST_F(InputTest, PointsAtAnElementThatABarWouldCover) {
  Show(LoggingPage(R"html(<style>
nav{position:fixed;top:0;width:100%;height:80px;background:#ccc}</style>
<div style="height:1500px"></div>
<button onmouseenter="log('over')">Covered</button>
<div style="height:3000px"></div><nav>Bar</nav>
<script>scrollTo(0,3000)</script>)html"));
  ExpectOk(Act(RefOf("button \"Covered\""), ElementAction::kHover));
  ExpectLog("over");
}

TEST_F(InputTest, APressOpensAFilePicker) {
  const auto notices = std::make_shared<Notices>();
  manager_->AddNoticeObserver(
      [notices](const std::string&, const PageNotice& notice) {
        notices->Add(notice);
      });
  Show(LoggingPage(R"html(<input type=file aria-label=Attach
  onchange="log(files[0].name)">)html"));
  ExpectOk(Act(RefOf("button \"Attach"), ElementAction::kPress));
  EXPECT_EQ(notices->Wait("filepicker.opened").details["kind"], "file");
  Pending<bool> answered;
  manager_->GetFiles(session_, [done = answered.Function()](
                                   const std::shared_ptr<SessionFiles>& files) {
    done(files && !files->AnswerPicker(kPerson, 1, {{"a.txt", "", "content"}}));
  });
  EXPECT_TRUE(answered.Get());
  ExpectLog("a.txt");
}

// The page takes nothing while its dialog is open. What was down goes up after
// that, and nothing gets lost or stuck.
TEST_F(InputTest, AButtonGoesUpAfterTheDialogThatItHasOpened) {
  const auto notices = std::make_shared<Notices>();
  manager_->AddNoticeObserver(
      [notices](const std::string&, const PageNotice& notice) {
        notices->Add(notice);
      });
  Show(LoggingPage(R"html(<style>body{height:100vh}</style><script>
onmousedown=()=>{log('down');if(seen.length==1)alert('Careful')};
onmouseup=()=>log('up');onclick=()=>log('click');</script>)html"));
  for (const std::string& caller :
       {std::string(kAgent), std::string("agent")}) {
    SCOPED_TRACE(caller);
    ExpectLoads(tab_, "/input", "ready");
    const size_t before = notices->Count("dialog.opened");
    ExpectOk(StartSending(ClickAt{{10, 20}}, caller).Get());
    PageNotice opened = notices->Wait("dialog.opened", before + 1);
    EXPECT_EQ(opened.details["text"], "Careful");
    EXPECT_EQ(Send(ClickAt{{10, 20}}).error, InputError::kDialogOpen);
    Pending<DialogResult> answered;
    manager_->Do(
        [tab = tab_, done = answered.Function()](SessionActions& actions) {
          actions.AnswerDialog(tab, "", kPerson, {true, {}}, done);
        });
    EXPECT_FALSE(answered.Get().error);
    ExpectLog("down|up|click");
    ExpectOk(Send(ClickAt{{10, 20}}));
    ExpectLog("down|up|click|down|up|click");
  }
}

TEST_F(InputTest, ReleasesTheKeysOfACallerThatIsGone) {
  Show(LoggingPage(R"html(<style>body{height:100vh}</style><script>
onkeydown=event=>log('down '+event.key);onkeyup=event=>log('up '+event.key);
onclick=event=>log('click '+event.shiftKey);</script>)html"));
  ExpectOk(Send(PressKeys{"Shift", KeyStroke::kDown}));
  ExpectOk(Send(ClickAt{{10, 20}}));
  ExpectLog("down Shift|click true");
  manager_->ReleaseInput(session_, "agent");
  ExpectLog("down Shift|click true|up Shift");
  ExpectOk(Send(ClickAt{{10, 20}}));
  ExpectLog("down Shift|click true|up Shift|click false");
}

TEST_F(InputTest, ATabWithoutAPageTakesNoInput) {
  session_ = OpenSession();
  ASSERT_NE(session_, "");
  tab_ = OpenTab(session_);
  EXPECT_EQ(Send(ClickAt{{10, 20}}).error, InputError::kNoPicture);
}

}  // namespace
}  // namespace t1000
