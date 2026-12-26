// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SESSION_ADDRESS_DOCUMENT_H_
#define T1000_SESSION_ADDRESS_DOCUMENT_H_

#include <algorithm>
#include <cstdint>

namespace t1000 {

// Finds out the number of the page at a tab's address. The engine tells of
// addresses without a number, and of numbers without an address, but in the
// order in which things happen: when it says that nothing loads any more, the
// newest number is that of the page at the address. 0 stands for no number.
class AddressDocument {
 public:
  // The engine says where the tab is, |elsewhere| than the last time or not.
  // Not for what it has said before: that may be about the page before.
  void Move(bool elsewhere, bool is_loading) {
    if (elsewhere) {
      document_ = 0;
    }
    if (!is_loading) {
      document_ = newest_;
    }
  }
  // It tells of the page with this number: its title, or that it has loaded.
  void Found(uint64_t document) {
    if (document == 0) {
      return;
    }
    newest_ = std::max(newest_, document);
    // If the address is known already, this may be the page of the next one.
    if (document_ == 0) {
      document_ = newest_;
    }
  }
  // A navigation has ended without a page. The one that was there has this
  // number now.
  void GoOnAs(uint64_t document) {
    if (document_ == newest_) {
      document_ = std::max(document_, document);
    }
    Found(document);
  }
  // Somebody asks for an address, which may be the same one.
  void Ask() { asked_after_ = newest_; }

  // The page at the address.
  uint64_t Current() const { return document_; }
  // The same, but not if it has been there before Ask().
  uint64_t SinceAsked() const {
    return document_ > asked_after_ ? document_ : 0;
  }

 private:
  uint64_t newest_ = 0;
  uint64_t document_ = 0;
  uint64_t asked_after_ = 0;
};

}  // namespace t1000

#endif  // T1000_SESSION_ADDRESS_DOCUMENT_H_
