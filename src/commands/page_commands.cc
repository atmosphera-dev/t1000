// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "commands/page_commands.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "commands/acting.h"
#include "commands/base64.h"
#include "commands/schema_parts.h"
#include "commands/session_problems.h"
#include "feed/compose.h"
#include "feed/crop.h"
#include "feed/encode.h"
#include "feed/settled.h"
#include "session/page_settled.h"

namespace t1000 {
namespace {

// Longer than a page may take to settle.
constexpr TaskQueue::Duration kPictureLimit = std::chrono::seconds(10);

CommandResult NoPicture() {
  return Failed("no-picture",
                "The tab shows no picture. If it is new or its page has "
                "crashed, go to a page with tab.goto.");
}

bool HasConflictingContinuation(const ReadPageOptions& options) {
  return options.from > 0 &&
         (options.full || !options.root.empty() || options.interactive_only ||
          options.max_depth > 0);
}

CommandDefinition ReadCommand(const SessionServices& services) {
  const SnapshotOptions standard;
  CommandDefinition command;
  command.name = "page.read";
  command.description =
      "Returns the page as text: one line for each element, with its role, "
      "name, state and value. Elements you can use have a ref like \"e12\", "
      "which other commands take. If you read the page again, you get only "
      "what has changed since: \"+\" marks a new line, \"~\" a changed one, "
      "\"x\" one that is gone. Unread lines say so. A cut answer gives "
      "\"from\" "
      "to read on, and headings of the rest with refs and line numbers.";
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"ref", TextProperty("Only this element and what is in it, all of it. "
                            "Without it: the page.")},
       {"interactive", FlagProperty("Only what you can act on, as a flat list. "
                                    "Much shorter.")},
       {"full",
        FlagProperty("The whole page, not only what has changed. If you "
                     "no longer have the page.")},
       {"from", NumberProperty("Read on from this line of your last reading, "
                               "as its hint says. Changes come first.")},
       {"depth", NumberProperty("Leave out what is nested deeper than this. "
                                "Without it, or 0: nothing.")},
       {"characters",
        NumberProperty("Stop after about this many. Without it: " +
                       std::to_string(standard.max_characters) + ".")}},
      {"tab"});
  command.page_use = PageUse::kSee;
  command.handler = [manager = services.manager](const CommandCall& call,
                                                 const CommandDone& reply) {
    ReadPageOptions options = PageOptionsFrom(call.parameters);
    options.reader = InputCaller(call.caller);
    options.full = call.parameters.value("full", false);
    if (HasConflictingContinuation(options)) {
      return reply(
          Failed("bad-parameters",
                 "Use \"from\" without full, ref, interactive or depth."));
    }
    manager->ReadPage(
        call.parameters["tab"], options,
        [reply](const ReadPageResult& read) { reply(DescribePage(read)); });
  };
  return command;
}

using PictureDone = std::function<void(const std::optional<FeedPicture>&)>;

struct Viewer {
  Caller caller;
  std::string session;
  std::string tab;
};

// Calls |*done| with a picture that |viewer| may see, once the page has
// settled, or with nothing when the tab ends. Stops when |*done| is null. All
// tries together have the time until |deadline| to find a quiet moment: a page
// that never stops moving is then taken as it is.
void WhenSettledFor(const SessionServices& services,
                    const Viewer& viewer,
                    const std::shared_ptr<TabFeed>& feed,
                    TaskQueue::TimePoint deadline,
                    const std::shared_ptr<PictureDone>& done) {
  SettleOptions options;
  options.limit =
      std::max(deadline - services.core->Now(), TaskQueue::Duration::zero());
  WhenSettled(services.core, feed, options,
              [=](const std::optional<FeedPicture>& picture) {
                const PictureDone take = *done;
                if (!take) {
                  return;
                }
                if (!picture || services.shown->Ask(
                                    viewer.caller, viewer.session, viewer.tab,
                                    *picture) == PictureAnswer::kShow) {
                  return take(picture);
                }
                services.core->PostDelayed(ShownPictures::kAskAgain, [=] {
                  WhenSettledFor(services, viewer, feed, deadline, done);
                });
              });
}

CommandDefinition ScreenshotCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "page.screenshot";
  command.description =
      "Returns a picture of what the tab shows, once the page has stopped "
      "changing for a moment. Use it for what page.read cannot tell: layout, "
      "colors, images, charts. page.read is faster and gives refs to act on.";
  Json format =
      TextProperty("Without it: png, which is exact. jpeg is smaller.");
  format["enum"] = {"png", "jpeg"};
  Json max_side = NumberProperty(
      "Make the picture smaller if a side is longer than this many pixels. "
      "Without it, or 0: never.");
  max_side["maximum"] = std::numeric_limits<int>::max();
  command.schema = ObjectSchema(
      {{"tab", TabProperty()},
       {"ref", TextProperty("Only this element. Without it: all that the tab "
                            "shows.")},
       {"format", std::move(format)},
       {"max_side", std::move(max_side)}},
      {"tab"});
  command.page_use = PageUse::kSee;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    ScreenshotOptions options;
    options.jpeg = call.parameters.value("format", "") == "jpeg";
    options.max_side = call.parameters.value("max_side", 0);
    const std::string tab = call.parameters["tab"];
    const std::string ref = call.parameters.value("ref", "");
    const Viewer viewer{call.caller, call.session, tab};
    // A new tab shows nothing, and a crashed one nothing new.
    const auto limit = services.core->PostDelayed(
        kPictureLimit, [reply] { reply(NoPicture()); });
    const auto done = std::make_shared<PictureDone>();
    // The feed may keep its part of this until there is a picture.
    call.at_end([core = services.core, limit, done] {
      if (limit) {
        core->Cancel(*limit);
      }
      *done = nullptr;
    });
    *done = [=](const std::optional<FeedPicture>& picture) {
      if (!picture) {
        return reply(DescribePageError(PageError::kClosed));
      }
      const auto make = [=, picture = *picture](auto part) {
        ScreenshotOptions chosen = options;
        chosen.part = part;
        services.background->Post(
            [=] { reply(DescribeScreenshot(picture, chosen)); });
      };
      if (ref.empty()) {
        return make(std::nullopt);
      }
      // Only now: until the page has settled, the element may move.
      WithArea(services, tab, ref, reply, make);
    };
    services.manager->GetFeed(tab, [=](const std::shared_ptr<TabFeed>& feed) {
      if (!feed) {
        return reply(TabNotOpen());
      }
      WhenSettledFor(services, viewer, feed,
                     services.core->Now() + SettleOptions().limit, done);
    });
  };
  return command;
}

CommandDefinition ResizeCommand(const SessionServices& services) {
  CommandDefinition command;
  command.name = "tab.resize";
  command.description =
      "Changes the size of the page's viewport, for example to see how a page "
      "looks on a phone (390 x 844). References stay valid.";
  const auto side = [](const std::string& what) {
    Json property = NumberProperty(what + " in CSS pixels.");
    property["minimum"] = 1;
    property["maximum"] = std::numeric_limits<int>::max();
    return property;
  };
  Json scale = NumberProperty(
      "Pixels of a picture for each CSS pixel, 2 for a sharp one. Without it: "
      "1.");
  scale["minimum"] = 1;
  scale["maximum"] = 8;
  command.schema = ObjectSchema({{"tab", TabProperty()},
                                 {"width", side("Width")},
                                 {"height", side("Height")},
                                 {"scale", std::move(scale)}},
                                {"tab", "width", "height"});
  command.page_use = PageUse::kAct;
  command.handler = [services](const CommandCall& call,
                               const CommandDone& reply) {
    ViewSize size;
    size.width = call.parameters["width"];
    size.height = call.parameters["height"];
    size.scale = call.parameters.value("scale", 1);
    Act(services, call, reply,
        [tab = call.parameters["tab"], size, reply](SessionActions& actions) {
          actions.ResizeTab(tab, size, [reply](const ResizeTabResult& resized) {
            reply(DescribeResize(resized));
          });
        });
  };
  return command;
}

std::string_view ViewOf(const std::vector<uint8_t>& bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

}  // namespace

void WithArea(const SessionServices& services,
              const std::string& tab,
              const std::string& ref,
              const CommandDone& reply,
              std::function<void(const PageRect&)> next) {
  services.manager->LocateElement(
      tab, ref, [reply, next = std::move(next)](const LocateResult& located) {
        if (located.error) {
          reply(DescribePageError(*located.error));
        } else if (!located.in_view) {
          reply(Failed("not-in-view",
                       "This is not in the part of the page that the tab shows "
                       "now. Bring it there with page.act and "
                       "\"scroll-into-view\"."));
        } else {
          next(*located.in_view);
        }
      });
}

void ReadSettledPage(const SessionServices& services,
                     const std::string& tab,
                     const Caller& reader,
                     std::function<void(const ReadPageResult&)> done,
                     uint64_t document,
                     std::shared_ptr<const ActionWatch> action) {
  ReadPageOptions options;
  options.reader = InputCaller(reader);
  options.document = document;
  PageSettleOptions settle;
  settle.action = std::move(action);
  WhenPageSettled(
      services.core, services.manager, tab, settle,
      [manager = services.manager, tab, options, done = std::move(done)] {
        manager->ReadPage(tab, options, done);
      });
}

ReadPageOptions PageOptionsFrom(const Json& parameters) {
  ReadPageOptions options;
  options.root = parameters.value("ref", "");
  options.interactive_only = parameters.value("interactive", false);
  options.max_depth = parameters.value("depth", options.max_depth);
  options.max_characters =
      parameters.value("characters", options.max_characters);
  options.from = parameters.value("from", size_t{0});
  return options;
}

CommandResult DescribePage(const ReadPageResult& read) {
  if (read.error) {
    return DescribePageError(*read.error);
  }
  CommandResult result = Succeeded({{"text", read.text}});
  if (!read.read_on.empty()) {
    result.value["read_on"] = read.read_on;
  }
  if (read.is_changes) {
    result.value["changes"] = true;
  }
  if (read.is_new_tab) {
    result.value["note"] = "Go to a page with tab.goto.";
  }
  result.receipt = read.receipt;
  return result;
}

CommandResult DescribeResize(const ResizeTabResult& resized) {
  if (!resized.error) {
    return Succeeded(Json::object());
  }
  switch (*resized.error) {
    case ResizeTabError::kUnknownTab:
      return UnknownTab();
    case ResizeTabError::kNotReady:
      return DescribePageError(PageError::kNotReady);
    case ResizeTabError::kClosed:
      return DescribePageError(PageError::kClosed);
    case ResizeTabError::kBadSize:
      return BadSize();
    case ResizeTabError::kSuperseded:
      return AlwaysVisible(
          Failed("superseded",
                 "A newer tab.resize of the same tab replaced this one."));
  }
  std::abort();
}

CommandResult DescribeScreenshot(const FeedPicture& picture,
                                 const ScreenshotOptions& options) {
  const CommandResult no_picture =
      Failed("picture-failed",
             "The picture could not be made. Try again, or read the page with "
             "page.read.");
  Image image = Compose(picture);
  if (image.pixels.empty()) {
    return no_picture;
  }
  const double scale = picture.page->info().scale;
  PageRect area{0, 0, image.width / scale, image.height / scale};
  if (options.part) {
    // Whole pixels, so that nothing of the element is missing.
    const PageRect& part = *options.part;
    const int left = static_cast<int>(std::floor(part.x * scale));
    const int top = static_cast<int>(std::floor(part.y * scale));
    const int right =
        static_cast<int>(std::ceil((part.x + part.width) * scale));
    const int bottom =
        static_cast<int>(std::ceil((part.y + part.height) * scale));
    image = Crop(image, left, top, right - left, bottom - top);
    area = {left / scale, top / scale, image.width / scale,
            image.height / scale};
  }
  if (options.max_side > 0) {
    image = Shrink(std::move(image), options.max_side);
  }
  const std::vector<uint8_t> bytes = image.pixels.empty()
                                         ? std::vector<uint8_t>()
                                     : options.jpeg ? EncodeJpeg(image)
                                                    : EncodePng(image);
  if (bytes.empty()) {
    return no_picture;
  }
  return Succeeded({{"image",
                     {{"mime", options.jpeg ? "image/jpeg" : "image/png"},
                      {"data", ToBase64(ViewOf(bytes))}}},
                    {"pixels", std::to_string(image.width) + "x" +
                                   std::to_string(image.height)},
                    {"area",
                     {{"x", std::lround(area.x)},
                      {"y", std::lround(area.y)},
                      {"width", std::lround(area.width)},
                      {"height", std::lround(area.height)}}}});
}

void RegisterPageCommands(CommandRegistry& registry,
                          const SessionServices& services) {
  for (CommandDefinition (*const create)(const SessionServices&) :
       {ReadCommand, ScreenshotCommand, ResizeCommand}) {
    if (registry.Register(create(services))) {
      std::abort();
    }
  }
}

}  // namespace t1000
