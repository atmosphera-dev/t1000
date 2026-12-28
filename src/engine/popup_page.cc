// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/popup_page.h"

namespace t1000 {

bool PopupPage::TitleChanged(uint64_t document, std::string_view title) {
  return Take(document, title.empty());
}

bool PopupPage::Loaded(uint64_t document, int status) {
  return Take(document, status == 0);
}

bool PopupPage::Take(uint64_t document, bool says_nothing) {
  if (!first_document_) {
    first_document_ = document;
  }
  is_there_ |= !says_nothing || document != *first_document_;
  return is_there_;
}

}  // namespace t1000
