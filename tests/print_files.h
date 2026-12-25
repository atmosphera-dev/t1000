// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Lets GoogleTest print the types of files/ by name. Include it in every test
// that compares them.
#ifndef T1000_TESTS_PRINT_FILES_H_
#define T1000_TESTS_PRINT_FILES_H_

#include <array>
#include <cstddef>
#include <ostream>

#include "files/session_files.h"

namespace t1000 {

template <typename Enum, size_t size>
void PrintName(Enum value,
               const std::array<const char*, size>& names,
               std::ostream* out) {
  const auto number = static_cast<size_t>(value);
  *out << (number < size ? names[number] : "unknown");
}

// In the order of the declarations.

inline void PrintTo(DownloadFailure failure, std::ostream* out) {
  PrintName(failure,
            std::array{"kTooLarge", "kInterrupted", "kCancelled", "kPageGone"},
            out);
}

inline void PrintTo(DownloadState state, std::ostream* out) {
  PrintName(state, std::array{"kRunning", "kComplete", "kFailed"}, out);
}

inline void PrintTo(ReadDownloadError error, std::ostream* out) {
  PrintName(error, std::array{"kUnknownDownload", "kNotComplete", "kBadOffset"},
            out);
}

inline void PrintTo(ClipboardError error, std::ostream* out) {
  PrintName(error, std::array{"kBadFormat", "kTooLarge"}, out);
}

inline void PrintTo(PickerKind kind, std::ostream* out) {
  PrintName(kind, std::array{"kFile", "kFiles", "kFolder"}, out);
}

inline void PrintTo(PickerError error, std::ostream* out) {
  PrintName(error,
            std::array{"kUnknownPicker", "kNoFiles", "kTooManyFiles",
                       "kBadName", "kSameName", "kSeveralFolders", "kTooDeep"},
            out);
}

inline void PrintTo(const PageNotice& notice, std::ostream* out) {
  *out << notice.kind << " in \"" << notice.tab << "\"";
  for (const auto& [name, value] : notice.details) {
    *out << ", " << name << "=" << value;
  }
}

}  // namespace t1000

#endif  // T1000_TESTS_PRINT_FILES_H_
