// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FILES_PICKED_FILES_H_
#define T1000_FILES_PICKED_FILES_H_

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "engine/page_requests.h"

namespace t1000 {

// A file that a caller hands to a page.
struct UploadFile {
  // For a folder, the path from there: "photos/2026/a.png". All files of an
  // answer are then in the same folder, here "photos".
  std::string name;
  std::string type;  // The MIME type, or "" to let the browser guess.
  std::string content;
};

enum class PickerError {
  kUnknownPicker,  // Or it has been answered, or the page has gone.
  kNoFiles,        // To answer with none, refuse.
  kTooManyFiles,   // The page takes one.
  kBadName,        // Empty, not UTF-8, a path where a name is due, or the like.
  kSameName,       // Two in one folder, or a file and a folder.
  kSeveralFolders,
  kTooDeep,  // More than kMaxFolderDepth folders in each other.
};

inline constexpr size_t kMaxFolderDepth = 100;

struct PickedFilesResult {
  std::optional<PickerError> error;
  PickedFiles files;
};

// What a picker of this kind takes, made from |files|.
PickedFilesResult MakePickedFiles(PickerKind kind,
                                  std::vector<UploadFile> files);

}  // namespace t1000

#endif  // T1000_FILES_PICKED_FILES_H_
