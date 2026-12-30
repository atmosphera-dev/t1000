// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CORE_RECEIPT_H_
#define T1000_CORE_RECEIPT_H_

#include <functional>
#include <utility>

namespace t1000 {

// Goes along with an answer, for the one who has written down that somebody
// knows it by now. An answer can get lost on many ways, so that is what counts
// if nobody says that it has arrived: |lost| is called when all have let go.
class Receipt {
 public:
  explicit Receipt(std::function<void()> lost) : lost_(std::move(lost)) {}
  Receipt(const Receipt&) = delete;
  Receipt& operator=(const Receipt&) = delete;
  ~Receipt() {
    if (lost_) {
      lost_();
    }
  }

  void Arrived() { lost_ = nullptr; }

 private:
  std::function<void()> lost_;
};

}  // namespace t1000

#endif  // T1000_CORE_RECEIPT_H_
