// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_STREAM_START_H_
#define T1000_ENGINE_STREAM_START_H_

#include <cstdint>
#include <optional>
#include <string_view>

namespace t1000 {

// Tells when to start a view's stream and the description of its page. If the
// view gets another document at that moment, Alloy 0.2.0 drops the start, and
// it refuses to start again.
//
// A popup is about to do just that: it is created with an empty document, and
// its page follows, even if that is only "about:blank". So its stream waits
// until something says that the page is there. All other views start at once.
//
// Each method takes one event and is true if the stream has to start now, which
// happens once.
class StreamStart {
 public:
  enum class View { kOrdinary, kPopup };

  explicit StreamStart(View view) : waits_for_page_(view == View::kPopup) {}

  bool Created();
  bool TitleChanged(uint64_t document, std::string_view title);
  bool Loaded(uint64_t document, int status);

 private:
  // True for the empty document that comes before the page. It has no title and
  // no HTTP status, and comes first if it comes at all. Alloy names a page
  // without a title after its address.
  bool IsEmpty(uint64_t document, bool says_nothing);
  bool Start();

  const bool waits_for_page_;
  bool started_ = false;
  std::optional<uint64_t> first_document_;
};

}  // namespace t1000

#endif  // T1000_ENGINE_STREAM_START_H_
