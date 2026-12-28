// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_POPUP_PAGE_H_
#define T1000_ENGINE_POPUP_PAGE_H_

#include <cstdint>
#include <optional>
#include <string_view>

namespace t1000 {

// Finds out when a popup's page is there. A popup is created with an empty
// document, and its page follows when its address has answered, even if that is
// only "about:blank".
//
// Each method takes one event and returns whether the page is there.
class PopupPage {
 public:
  bool TitleChanged(uint64_t document, std::string_view title);
  bool Loaded(uint64_t document, int status);

 private:
  // |says_nothing|: the empty document has no title and no HTTP status, and
  // comes first if it comes at all. Alloy names a page without a title after
  // its address.
  bool Take(uint64_t document, bool says_nothing);

  bool is_there_ = false;
  std::optional<uint64_t> first_document_;
};

}  // namespace t1000

#endif  // T1000_ENGINE_POPUP_PAGE_H_
