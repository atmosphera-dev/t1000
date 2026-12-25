// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_RECORDER_ALLOCATED_H_
#define T1000_RECORDER_ALLOCATED_H_

#include <new>

namespace t1000::recorder {

// For what FFmpeg allocates: it returns null where "new" would throw.
template <typename T>
T* Allocated(T* memory) {
  if (!memory) {
    throw std::bad_alloc();
  }
  return memory;
}

}  // namespace t1000::recorder

#endif  // T1000_RECORDER_ALLOCATED_H_
