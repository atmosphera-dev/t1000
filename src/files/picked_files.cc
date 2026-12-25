// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/picked_files.h"

#include <map>
#include <memory>
#include <string_view>
#include <utility>

namespace t1000 {
namespace {

// How many bytes the character at the start of |text| has, or 0 if it is not
// valid UTF-8.
size_t CharacterSize(std::string_view text) {
  const auto byte = [&](size_t i) { return static_cast<uint8_t>(text[i]); };
  const uint8_t first = byte(0);
  if (first < 0x80) {
    return 1;
  }
  const size_t size = first >= 0xC2 && first < 0xE0   ? 2
                      : first >= 0xE0 && first < 0xF0 ? 3
                      : first >= 0xF0 && first < 0xF5 ? 4
                                                      : 0;
  if (size == 0 || text.size() < size) {
    return 0;
  }
  for (size_t i = 1; i < size; ++i) {
    if ((byte(i) & 0xC0) != 0x80) {
      return 0;
    }
  }
  // Longer than needed, a surrogate, or beyond the last character.
  const bool wrong =
      (first == 0xE0 && byte(1) < 0xA0) || (first == 0xED && byte(1) > 0x9F) ||
      (first == 0xF0 && byte(1) < 0x90) || (first == 0xF4 && byte(1) > 0x8F);
  return wrong ? 0 : size;
}

bool IsUtf8(std::string_view text) {
  while (!text.empty()) {
    const size_t size = CharacterSize(text);
    if (size == 0) {
      return false;
    }
    text.remove_prefix(size);
  }
  return true;
}

// These are the names Alloy accepts.
bool IsGoodName(std::string_view name) {
  return !name.empty() && name != "." && name != ".." &&
         name.find_first_of(std::string_view("/\\\0", 3)) ==
             std::string_view::npos &&
         IsUtf8(name);
}

std::vector<std::string> SplitPath(std::string_view path) {
  std::vector<std::string> parts;
  while (true) {
    const size_t end = path.find('/');
    parts.emplace_back(path.substr(0, end));
    if (end == std::string_view::npos) {
      return parts;
    }
    path.remove_prefix(end + 1);
  }
}

// A folder while it is being filled.
struct Folder {
  std::map<std::string, Folder> folders;
  std::map<std::string, UploadFile> files;
};

std::optional<PickerError> AddFile(Folder& root, UploadFile file) {
  const std::vector<std::string> path = SplitPath(file.name);
  if (path.size() < 2) {
    return PickerError::kBadName;
  }
  // A folder is built, handed over and freed recursively.
  if (path.size() > kMaxFolderDepth + 1) {
    return PickerError::kTooDeep;
  }
  for (const std::string& part : path) {
    if (!IsGoodName(part)) {
      return PickerError::kBadName;
    }
  }
  Folder* folder = &root;
  for (size_t i = 0; i + 1 < path.size(); ++i) {
    if (folder->files.contains(path[i])) {
      return PickerError::kSameName;
    }
    folder = &folder->folders[path[i]];
  }
  file.name = path.back();
  if (folder->folders.contains(file.name) ||
      !folder->files.emplace(path.back(), std::move(file)).second) {
    return PickerError::kSameName;
  }
  return std::nullopt;
}

std::shared_ptr<const PickedFile> MakeFile(UploadFile file) {
  auto picked = std::make_shared<PickedFile>();
  picked->name = std::move(file.name);
  picked->type = std::move(file.type);
  picked->content = std::move(file.content);
  return picked;
}

std::shared_ptr<const PickedFile> MakeFolder(const std::string& name,
                                             Folder folder) {
  auto picked = std::make_shared<PickedFile>();
  picked->name = name;
  picked->is_folder = true;
  for (auto& [child, content] : folder.folders) {
    picked->children.push_back(MakeFolder(child, std::move(content)));
  }
  for (auto& [child, file] : folder.files) {
    picked->children.push_back(MakeFile(std::move(file)));
  }
  return picked;
}

PickedFilesResult Refuse(PickerError error) {
  PickedFilesResult result;
  result.error = error;
  return result;
}

PickedFilesResult MakeOneFolder(std::vector<UploadFile> files) {
  Folder root;
  for (UploadFile& file : files) {
    if (const auto error = AddFile(root, std::move(file))) {
      return Refuse(*error);
    }
  }
  if (root.folders.size() != 1) {
    return Refuse(PickerError::kSeveralFolders);
  }
  PickedFilesResult result;
  auto& [name, folder] = *root.folders.begin();
  result.files.push_back(MakeFolder(name, std::move(folder)));
  return result;
}

}  // namespace

PickedFilesResult MakePickedFiles(PickerKind kind,
                                  std::vector<UploadFile> files) {
  if (files.empty()) {
    return Refuse(PickerError::kNoFiles);
  }
  for (const UploadFile& file : files) {
    if (!IsUtf8(file.type) || file.type.find('\0') != std::string::npos) {
      return Refuse(PickerError::kBadName);
    }
  }
  if (kind == PickerKind::kFolder) {
    return MakeOneFolder(std::move(files));
  }
  if (kind == PickerKind::kFile && files.size() > 1) {
    return Refuse(PickerError::kTooManyFiles);
  }
  PickedFilesResult result;
  for (UploadFile& file : files) {
    if (!IsGoodName(file.name)) {
      return Refuse(PickerError::kBadName);
    }
    result.files.push_back(MakeFile(std::move(file)));
  }
  return result;
}

}  // namespace t1000
