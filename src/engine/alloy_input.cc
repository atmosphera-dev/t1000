// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_input.h"

#include <chrono>

#include "include/alloy/alloy_guest_accessibility.h"
#include "include/alloy/alloy_guest_stream.h"
#include "include/internal/cef_types.h"

namespace t1000 {
namespace {

static_assert(kShiftHeld == EVENTFLAG_SHIFT_DOWN);
static_assert(kControlHeld == EVENTFLAG_CONTROL_DOWN);
static_assert(kAltHeld == EVENTFLAG_ALT_DOWN);
static_assert(kMetaHeld == EVENTFLAG_COMMAND_DOWN);
static_assert(kLeftButtonHeld == EVENTFLAG_LEFT_MOUSE_BUTTON);
static_assert(kMiddleButtonHeld == EVENTFLAG_MIDDLE_MOUSE_BUTTON);
static_assert(kRightButtonHeld == EVENTFLAG_RIGHT_MOUSE_BUTTON);
static_assert(static_cast<int>(MouseButton::kLeft) == MBT_LEFT);
static_assert(static_cast<int>(MouseButton::kMiddle) == MBT_MIDDLE);
static_assert(static_cast<int>(MouseButton::kRight) == MBT_RIGHT);

uint64_t NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

const char* NameOf(PointerInput::Kind kind) {
  switch (kind) {
    case PointerInput::Kind::kMove:
      return "move";
    case PointerInput::Kind::kDown:
      return "down";
    case PointerInput::Kind::kUp:
      return "up";
  }
  return "";
}

cef_key_event_type_t TypeOf(KeyInput::Kind kind) {
  switch (kind) {
    case KeyInput::Kind::kDown:
      return KEYEVENT_RAWKEYDOWN;
    case KeyInput::Kind::kUp:
      return KEYEVENT_KEYUP;
    case KeyInput::Kind::kCharacter:
      return KEYEVENT_CHAR;
  }
  return KEYEVENT_KEYUP;
}

class Sender {
 public:
  Sender(AlloyGuestView& view, const InputTarget& target)
      : view_(view), stream_(view.GetStream()), target_(target) {}

  uint64_t operator()(const PointerInput& input) const {
    const SurfacePoint point = OnSurface(target_.drop_down, input.x, input.y);
    const bool moves = input.kind == PointerInput::Kind::kMove;
    // Chromium joins only moves with the same flags. This one is for keys, so a
    // page cannot see it in a move.
    const uint32_t apart = input.step == 2 ? EVENTFLAG_IS_REPEAT : 0;
    return stream_ ? stream_->SendPointer(
                         target_.source, target_.document, target_.geometry,
                         point.surface, point.x, point.y, NameOf(input.kind),
                         static_cast<int>(input.button),
                         moves ? 0 : input.clicks, input.held | apart, NowUs())
                   : 0;
  }

  uint64_t operator()(const WheelInput& input) const {
    const SurfacePoint point = OnSurface(target_.drop_down, input.x, input.y);
    // For Alloy, a positive number moves the content into sight.
    return stream_ ? stream_->SendWheel(target_.source, target_.document,
                                        target_.geometry, point.surface,
                                        point.x, point.y, -input.right,
                                        -input.down, input.held, NowUs())
                   : 0;
  }

  uint64_t operator()(const KeyInput& input) const {
    CefKeyEvent event;
    event.type = TypeOf(input.kind);
    event.modifiers = input.held;
    event.windows_key_code = input.windows_code;
    event.native_key_code = input.native_code;
    event.character = input.character;
    event.unmodified_character = input.plain_character;
    event.is_system_key = (input.held & kAltHeld) != 0;
    return stream_ ? stream_->SendKey(target_.source, target_.document,
                                      target_.geometry, event, NowUs())
                   : 0;
  }

  uint64_t operator()(const TextInput& input) const {
    constexpr auto kNothing = static_cast<uint32_t>(-1);
    return stream_ ? stream_->CommitText(
                         target_.source, target_.document, target_.geometry,
                         input.text, CefRange(kNothing, kNothing), 0, NowUs())
                   : 0;
  }

  uint64_t operator()(const FocusInput&) const {
    return stream_ ? stream_->SendFocus(target_.source, target_.document,
                                        target_.geometry, true, NowUs())
                   : 0;
  }

  uint64_t operator()(const ElementInput& input) const {
    const CefRefPtr<AlloyGuestAccessibility> page = view_.GetAccessibility();
    return page ? page->SendAction(
                      target_.source, target_.document, target_.geometry,
                      input.frame, input.frame_incarnation, input.node,
                      input.node_incarnation, input.action, input.value,
                      input.selection_start, input.selection_end, NowUs())
                : 0;
  }

 private:
  AlloyGuestView& view_;
  const CefRefPtr<AlloyGuestStream> stream_;
  const InputTarget& target_;
};

}  // namespace

uint64_t SendAlloyInput(AlloyGuestView& view,
                        const InputTarget& target,
                        const Input& input) {
  return std::visit(Sender(view, target), input);
}

SurfacePoint OnSurface(const std::optional<ViewRect>& drop_down, int x, int y) {
  if (drop_down && x >= drop_down->x && y >= drop_down->y &&
      x - drop_down->x < drop_down->width &&
      y - drop_down->y < drop_down->height) {
    return {1, x - drop_down->x, y - drop_down->y};
  }
  return {0, x, y};
}

}  // namespace t1000
