// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_COMMANDS_FILE_COMMANDS_H_
#define T1000_COMMANDS_FILE_COMMANDS_H_

#include <vector>

#include "commands/registry.h"
#include "commands/session_services.h"
#include "files/session_files.h"

namespace t1000 {

// Adds "download.list", "download.read", "download.remove", "files.answer",
// "files.refuse", "clipboard.read" and "clipboard.write".
void RegisterFileCommands(CommandRegistry& registry,
                          const SessionServices& services);

CommandResult DescribeDownloads(const std::vector<DownloadInfo>& downloads);
// |chunk| starts at |offset|. Its text, or base64 if it is not text.
CommandResult DescribeChunk(const DownloadChunk& chunk, uint64_t offset);
CommandResult DescribePickerError(PickerError error);
CommandResult DescribeClipboard(const ClipboardContents& contents);

// How many of the first bytes of |bytes| are whole characters of a text in
// UTF-8. Nothing if it is not one. Only the last character may be cut.
std::optional<size_t> FindTextSize(std::string_view bytes);

}  // namespace t1000

#endif  // T1000_COMMANDS_FILE_COMMANDS_H_
