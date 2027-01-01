// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/input_commands.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "commands/acting.h"
#include "commands/click_note.h"
#include "commands/page_commands.h"
#include "commands/schema_parts.h"
#include "commands/scroll_page.h"
#include "commands/session_problems.h"
#include "input/keys.h"
#include "input/tab_input.h"
#include "page/actions.h"

namespace t1000 {
namespace {

using InputDone = std::function<void(const InputResult&)>;
// Sends the input of one call. Refuses it by calling |reply| instead.
using SendAction = std::function<void(const SessionServices& services,
                                      const CommandCall& call,
                                      const CommandDone& reply,
                                      const InputDone& done)>;

// What else there is to say about input that has arrived, for the result.
using TellMore = std::function<void(Json more)>;
// Finds that out. |before| is the last event of the session before the input.
using LookAfter = std::function<void(const SessionServices& services,
                                     const CommandCall& call,
                                     uint64_t before,
                                     const TellMore& tell)>;

Json ActionNames() {
  Json names = Json::array();
  for (const ElementAction action : kElementActions) {
    names.push_back(NameOf(action));
  }
  return names;
}

ElementAction ActionOf(const std::string& name) {
  for (const ElementAction action : kElementActions) {
    if (name == NameOf(action)) {
      return action;
    }
  }
  std::abort();  // The schema allows no other.
}

// The parameters as the details of an event, without the tab.
std::map<std::string, std::string> DetailsOf(const CommandCall& call) {
  std::map<std::string, std::string> details = {{"by", call.caller.label},
                                                {"by_kind", "person"}};
  for (const auto& [name, value] : call.parameters.items()) {
    if (name != "tab" && name != "read") {
      details[name] =
          value.is_string() ? value.get<std::string>() : ToText(value);
    }
  }
  return details;
}

// "page.click" becomes "input.click".
std::string EventName(const std::string& command) {
  return "input" + command.substr(command.find('.'));
}

// |reply| for a result to which |more| belongs as well.
CommandDone WithMore(const CommandDone& reply, const Json& more) {
  return [reply, more](CommandResult result) {
    if (!result.error) {
      result.value.update(more);
    }
    reply(result);
  };
}

// How long the hand rested each time, so that one can see what a run did.
Json PausesOf(const InputResult& result) {
  if (result.rests.empty()) {
    return Json::object();
  }
  Json pauses = Json::array();
  for (const TaskQueue::Duration rest : result.rests) {
    pauses.push_back(
        std::chrono::duration_cast<std::chrono::milliseconds>(rest).count());
  }
  return {{"pauses_ms", std::move(pauses)}};
}

// What there is to say about how the mouse was used.
Json AboutMouse(const InputResult& result) {
  Json about = PausesOf(result);
  const auto note = result.hits ? NoteOnClick(*result.hits) : std::nullopt;
  if (note) {
    about["note"] = *note;
  }
  if (result.scrolled) {
    about.update(DescribeScroll(*result.scrolled));
  }
  return about;
}

CommandResult MentionNavigation(const SessionServices& services,
                                const CommandCall& call,
                                CommandResult result) {
  if (!result.error && !call.parameters.value("read", false) &&
      services.manager->IsNavigating(call.parameters["tab"])) {
    const std::string before = result.value.value("note", "");
    result.value["note"] =
        (before.empty() ? "" : before + " ") +
        "The tab is loading another page. Use wait with until \"loaded\", "
        "then page.read.";
  }
  return result;
}

void ReplyToInput(const SessionServices& services,
                  const CommandCall& call,
                  const InputResult& result,
                  const std::shared_ptr<const ActionWatch>& action,
                  const CommandDone& reply) {
  if (!action) {
    return reply(DescribeInput(result, call.caller.kind));
  }
  ReadSettledPage(
      services, call.parameters["tab"], call.caller,
      [reply, result, kind = call.caller.kind](const ReadPageResult& read) {
        CommandResult page = DescribePage(read);
        if (!page.error && result.is_unconfirmed) {
          // The text may be from before it.
          page.value.update(DescribeInput(result, kind).value);
        }
        reply(page);
      },
      0, action);
}

CommandDefinition InputCommand(const char* name,
                               const char* description,
                               const SessionServices& services,
                               Json properties,
                               Json required,
                               SendAction send,
                               LookAfter look = nullptr) {
  CommandDefinition command;
  command.name = name;
  command.description = description;
  properties["tab"] = TabProperty();
  properties["read"] = FlagProperty(
      "Also return the page, as page.read does, once it seems to have reacted, "
      "also to the answers of requests that this has caused. Waits for at most "
      "3 seconds.");
  required.push_back("tab");
  command.schema = ObjectSchema(std::move(properties), std::move(required));
  command.page_use = PageUse::kAct;
  command.handler = [services, send = std::move(send), look = std::move(look)](
                        const CommandCall& call, const CommandDone& reply) {
    const uint64_t period = services.sharing->Period(call.session);
    const uint64_t before = services.journals->Last(call.session);
    // Null if nobody wants to read the page after it.
    const auto action = call.parameters.value("read", false)
                            ? std::make_shared<const ActionWatch>(
                                  services.manager, call.parameters["tab"])
                            : nullptr;
    send(services, call, reply,
         [services, call, reply, period, before, look,
          action](const InputResult& result) {
           if (result.error) {
             return reply(DescribeInput(result, call.caller.kind));
           }
           if (call.caller.kind == CallerKind::kPerson) {
             services.sharing->Note(call.session, period,
                                    {EventName(call.command),
                                     call.parameters["tab"], DetailsOf(call)});
           }
           const CommandDone answer = WithMore(
               [services, call, reply](CommandResult completed) {
                 reply(MentionNavigation(services, call, std::move(completed)));
               },
               AboutMouse(result));
           if (!look) {
             return ReplyToInput(services, call, result, action, answer);
           }
           look(services, call, before,
                [services, call, result, action, answer](const Json& more) {
                  ReplyToInput(services, call, result, action,
                               WithMore(answer, more));
                });
         });
  };
  return command;
}

// Sends what |make| makes of the parameters.
SendAction Sending(TabInput (*make)(const Json& parameters)) {
  return [make](const SessionServices& services, const CommandCall& call,
                const CommandDone& reply, const InputDone& done) {
    Act(services, call, reply,
        [tab = call.parameters["tab"], caller = InputCaller(call.caller),
         input = make(call.parameters), done](SessionActions& actions) {
          actions.SendInput(tab, caller, input, done);
        });
  };
}

Json PositionProperty(const std::string& what) {
  Json property = NumberProperty(
      what +
      ", in CSS pixels from the upper left corner of what the tab "
      "shows.");
  property["maximum"] = std::numeric_limits<int>::max();
  return property;
}

// Both ways.
Json DistanceProperty(const std::string& description) {
  return {{"type", "integer"},
          {"minimum", -1000000},
          {"maximum", 1000000},
          {"description", description}};
}

Json ButtonProperty() {
  Json property = TextProperty("Without it: left.");
  property["enum"] = {"left", "middle", "right"};
  return property;
}

Json HeldProperty() {
  return TextProperty(
      "Keys to hold meanwhile, like \"Control\" or "
      "\"Control+Shift\".");
}

MouseButton ButtonFrom(const Json& parameters) {
  const std::string name = parameters.value("button", "left");
  return name == "right"    ? MouseButton::kRight
         : name == "middle" ? MouseButton::kMiddle
                            : MouseButton::kLeft;
}

CommandDefinition ActCommand(const SessionServices& services) {
  Json action = TextProperty(
      "\"press\" uses a button, link or checkbox, or chooses an option, "
      "without the mouse: take it to get on. \"click\" goes there with the "
      "mouse and clicks on whatever is there then: take it to test what people "
      "meet. "
      "\"set-value\" replaces what a field holds, or chooses the option of a "
      "drop-down list that reads like the value. \"select-text\" selects all "
      "of a field.");
  action["enum"] = ActionNames();
  return InputCommand(
      "page.act",
      "Does something to an element that page.read has shown: press a button, "
      "fill in a field, choose an option. It works wherever the element is on "
      "the page, so prefer it to page.click.",
      services,
      {{"ref", TextProperty("The element, like \"e12\".")},
       {"action", std::move(action)},
       {"value", TextProperty("For \"set-value\" only: the new text, or the "
                              "option by its text or else by its value.")}},
      {"ref", "action"},
      [](const SessionServices& given, const CommandCall& call,
         const CommandDone& reply, const InputDone& done) {
        ElementOperation operation;
        operation.ref = call.parameters["ref"];
        operation.action = ActionOf(call.parameters["action"]);
        operation.value = call.parameters.value("value", "");
        if (call.parameters.contains("value") !=
            (operation.action == ElementAction::kSetValue)) {
          return reply(AlwaysVisible(
              Failed("bad-parameters",
                     "\"set-value\" needs a value, and no other action takes "
                     "one. To press keys, use page.press.")));
        }
        Act(given, call, reply,
            [tab = call.parameters["tab"], caller = InputCaller(call.caller),
             operation, done](SessionActions& actions) {
              actions.ActOnElement(tab, caller, operation, done);
            });
      });
}

CommandDefinition ClickCommand(const SessionServices& services) {
  Json count = NumberProperty("2 for a double-click. Without it: 1.");
  count["minimum"] = 1;
  count["maximum"] = 3;
  return InputCommand(
      "page.click",
      "Clicks at a position, as seen in page.screenshot. For things without a "
      "ref, like a map or a drawing; otherwise use page.act.",
      services,
      {{"x", PositionProperty("From the left")},
       {"y", PositionProperty("From the top")},
       {"button", ButtonProperty()},
       {"count", std::move(count)},
       {"held", HeldProperty()}},
      {"x", "y"}, Sending([](const Json& given) -> TabInput {
        return ClickAt{{given["x"], given["y"]},
                       ButtonFrom(given),
                       given.value("count", 1),
                       given.value("held", "")};
      }));
}

// |given| has either a position or a path, and the path is not empty.
bool SaysWhereTo(const Json& given) {
  const bool has_x = given.contains("x");
  const bool has_path = given.contains("path");
  return has_x == given.contains("y") && has_x != has_path &&
         !(has_path && given["path"].empty());
}

TabInput MoveFrom(const Json& given) {
  MoveAlong move;
  move.held = given.value("held", "");
  if (given.contains("x")) {
    move.path = {{given["x"], given["y"]}};
    return move;
  }
  for (const Json& point : given["path"]) {
    move.path.push_back({point["x"], point["y"]});
  }
  return move;
}

CommandDefinition MoveCommand(const SessionServices& services) {
  const auto point = [] {
    return Json({{"x", PositionProperty("From the left")},
                 {"y", PositionProperty("From the top")}});
  };
  Json properties = point();
  properties["path"] = ListProperty(
      "Instead of x and y: places to pass one after the other, for a way that "
      "matters.",
      ObjectSchema(point(), {"x", "y"}));
  properties["held"] = HeldProperty();
  return InputCommand(
      "page.move",
      "Moves the mouse to a position, as seen in page.screenshot, without a "
      "click. The page sees the whole way from where the mouse was. For what "
      "follows the mouse: maps, charts, drawings, and menus that close when it "
      "leaves them. To point at an element, use page.act with \"hover\".",
      services, std::move(properties), Json::array(),
      [](const SessionServices& given, const CommandCall& call,
         const CommandDone& reply, const InputDone& done) {
        if (!SaysWhereTo(call.parameters)) {
          return reply(AlwaysVisible(
              Failed("bad-parameters",
                     "Give either x and y, or a path of at least one "
                     "point.")));
        }
        Sending(MoveFrom)(given, call, reply, done);
      });
}

CommandDefinition TypeCommand(const SessionServices& services) {
  return InputCommand(
      "page.type",
      "Types text where the cursor is, in any script. To fill in a field, "
      "page.act with \"set-value\" is one step; use this for editors and for "
      "fields that react to each letter, after page.act with \"focus\".",
      services, {{"text", TextProperty("The text.")}}, {"text"},
      Sending([](const Json& given) -> TabInput {
        return TypeText{given["text"]};
      }));
}

bool IsForCopying(const std::string& keys) {
  const auto chord = ParseKeys(keys);
  return chord && chord->modifiers.size() == 1 &&
         ModifierOf(chord->modifiers[0]) == kControlHeld &&
         (chord->key.plain_character == 'c' ||
          chord->key.plain_character == 'x');
}

// The copy comes to the clipboard a little after the page has got the keys. A
// caller who read the clipboard before would take the old content for the new.
void WaitForCopy(const SessionServices& services,
                 const CommandCall& call,
                 uint64_t before,
                 const TellMore& tell) {
  // What is copied under a blindfold is not told in the journal.
  if (!IsForCopying(call.parameters["keys"]) ||
      services.sharing->HasBlindfold(call.session)) {
    return tell(Json::object());
  }
  WaitOptions options;
  options.what = WaitFor::kEvent;
  options.session = call.session;
  options.tab = call.parameters["tab"];
  options.kinds = {"clipboard.written", "clipboard.refused"};
  options.after = before;
  options.time_limit = std::chrono::seconds(1);
  const WaitId wait = services.waits->Start(
      call.caller, options,
      [tell, sharing = services.sharing,
       session = call.session](const WaitResult& result) {
        if (result.outcome == WaitOutcome::kFound) {
          return tell(
              {{"copied", result.event->event.kind == "clipboard.written"}});
        }
        tell(result.outcome == WaitOutcome::kTimeout &&
                     !sharing->HasBlindfold(session)
                 ? Json({{"copied", false}})
                 : Json::object());
      });
  call.at_end([waits = services.waits, wait] { waits->Stop(wait); });
}

CommandDefinition PressCommand(const SessionServices& services) {
  return InputCommand(
      "page.press",
      "Presses a key or a combination, like \"Enter\", \"Tab\", \"Escape\", "
      "\"ArrowDown\" or \"Control+a\". It goes to the element that has the "
      "focus. For \"Control+c\" and \"Control+x\" the result says as "
      "\"copied\" whether the page copied anything; clipboard.read returns it. "
      "Under a blindfold \"copied\" is left out.",
      services,
      {{"keys", TextProperty("The key, with those held for it in front: "
                             "\"Control+Shift+ArrowLeft\".")}},
      {"keys"}, Sending([](const Json& given) -> TabInput {
        return PressKeys{given["keys"]};
      }),
      WaitForCopy);
}

CommandDefinition ScrollCommand(const SessionServices& services) {
  return InputCommand(
      "page.scroll",
      "Scrolls the page, or a box in it. Seldom needed: page.read shows the "
      "whole page, and page.act scrolls by itself. Use it before "
      "page.screenshot, or for pages that load more at the end. The result "
      "says how far it went, and whether that is the end.",
      services,
      {{"down", DistanceProperty("How far down, in CSS pixels. Less than 0 is "
                                 "up.")},
       {"right", DistanceProperty("How far to the right.")},
       {"ref", TextProperty("The box to scroll. Without it: what is in the "
                            "middle of the tab.")}},
      Json::array(),
      [](const SessionServices& given, const CommandCall& call,
         const CommandDone& reply, const InputDone& done) {
        if (!call.parameters.contains("down") &&
            !call.parameters.contains("right")) {
          return reply(AlwaysVisible(Failed(
              "bad-parameters", "Give down, right or both, to say how far.")));
        }
        WithArea(given, call.parameters["tab"],
                 call.parameters.value("ref", ""), reply,
                 [given, call, reply, done](const PageRect& area) {
                   ScrollPage(given, call, reply, area,
                              {call.parameters.value("right", 0),
                               call.parameters.value("down", 0)},
                              done);
                 });
      });
}

CommandDefinition DragCommand(const SessionServices& services) {
  return InputCommand(
      "page.drag",
      "Drags with the mouse from one position to another, as seen in "
      "page.screenshot: a slider, a selection, a drawing. Pages that use the "
      "browser's own drag and drop do not take it.",
      services,
      {{"x", PositionProperty("The start, from the left")},
       {"y", PositionProperty("The start, from the top")},
       {"to_x", PositionProperty("The end, from the left")},
       {"to_y", PositionProperty("The end, from the top")},
       {"held", HeldProperty()}},
      {"x", "y", "to_x", "to_y"}, Sending([](const Json& given) -> TabInput {
        return DragFromTo{{given["x"], given["y"]},
                          {given["to_x"], given["to_y"]},
                          MouseButton::kLeft,
                          given.value("held", "")};
      }));
}

}  // namespace

CommandResult DescribeInput(const InputResult& result, CallerKind caller) {
  if (!result.error) {
    // What usually holds is in the instructions, and not in every answer.
    return Succeeded(
        result.is_unconfirmed
            ? Json({{"note",
                     "The browser has done this, but the page is busy and has "
                     "not dealt with it yet. Wait, then read it. Do not do it "
                     "again before that."}})
            : Json::object());
  }
  switch (*result.error) {
    case InputError::kUnknownTab:
      return UnknownTab();
    case InputError::kNotReady:
      return DescribePageError(PageError::kNotReady);
    case InputError::kClosed:
      return DescribePageError(PageError::kClosed);
    case InputError::kUnknownReference:
      return DescribePageError(PageError::kUnknownReference);
    case InputError::kStaleReference:
      return DescribePageError(PageError::kStaleReference);
    case InputError::kNavigatedReference:
      return DescribePageError(PageError::kNavigatedReference);
    case InputError::kHistoryReference:
      return DescribePageError(PageError::kHistoryReference);
    case InputError::kForwardReference:
      return DescribePageError(PageError::kForwardReference);
    case InputError::kReloadedReference:
      return DescribePageError(PageError::kReloadedReference);
    case InputError::kUnsupported:
      return Failed("unsupported",
                    "This element cannot do that: " + result.detail +
                        ". An element in or around it may be the right one.");
    case InputError::kUnknownOption:
      return Failed("unknown-option", result.detail);
    case InputError::kNotOnScreen:
      return Failed("not-on-screen",
                    "The element has no place on the screen, so the pointer "
                    "cannot go there. Try \"press\", which needs none, or open "
                    "what it is in.");
    case InputError::kBadInput:
      return AlwaysVisible(Failed(
          "bad-input", "This cannot be sent: " + result.detail +
                           ". Keys have names like \"Enter\", \"Escape\", "
                           "\"ArrowDown\", \"F5\" and \"Control+a\"; for text "
                           "there is page.type."));
    case InputError::kNoPicture:
      return Failed("no-page",
                    "The tab shows no page that could take input. Go to one "
                    "with tab.goto, or wait with until \"loaded\".");
    case InputError::kPageChanged:
      return Failed("page-changed",
                    "The tab went to another page meanwhile. Some of this may "
                    "have reached the old one. Read the page before you go "
                    "on.");
    case InputError::kRefused:
      return Failed("refused",
                    "The browser did not take this. Read the page again and "
                    "retry.",
                    {{"engine_reason", result.detail}});
    case InputError::kNoAnswer:
      return Failed("no-answer",
                    "The page is too busy to take input. Read it to see "
                    "whether this arrived, before you try again.");
    case InputError::kCallerGone:
      return Failed("cancelled", "The caller went away.");
    case InputError::kBlindfoldChanged:
      return Failed("blindfold-changed",
                    "Somebody turned a blindfold on or off before all of this "
                    "had reached the page, so the rest was not passed on. Look "
                    "at the page, and do it again.");
    case InputError::kDialogOpen:
      return Failed("dialog-open",
                    "The page has opened a dialog and takes no input until "
                    "somebody has answered it.");
    case InputError::kExcluded:
      if (caller == CallerKind::kPerson) {
        return AlwaysVisible(NotInControl());
      }
      return AlwaysVisible(Failed(
          "not-in-control",
          "A person has taken control, so the rest of this was not done. Wait "
          "with until \"help-ended\". Then read the page before you go on."));
    case InputError::kNotInControl:
      return AlwaysVisible(NotInControl());
  }
  std::abort();
}

void RegisterInputCommands(CommandRegistry& registry,
                           const SessionServices& services) {
  for (CommandDefinition (*const create)(const SessionServices&) :
       {ActCommand, ClickCommand, MoveCommand, TypeCommand, PressCommand,
        ScrollCommand, DragCommand}) {
    if (registry.Register(create(services))) {
      std::abort();
    }
  }
}

}  // namespace t1000
