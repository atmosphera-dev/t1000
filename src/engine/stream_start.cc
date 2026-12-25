// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/stream_start.h"

#include <utility>

namespace t1000 {

bool StreamStart::Created() {
  return !waits_for_page_ && Start();
}

bool StreamStart::TitleChanged(uint64_t document, std::string_view title) {
  return !IsEmpty(document, title.empty()) && Start();
}

bool StreamStart::Loaded(uint64_t document, int status) {
  return !IsEmpty(document, status == 0) && Start();
}

bool StreamStart::IsEmpty(uint64_t document, bool says_nothing) {
  if (!first_document_) {
    first_document_ = document;
  }
  return says_nothing && document == *first_document_;
}

bool StreamStart::Start() {
  return !std::exchange(started_, true);
}

}  // namespace t1000
