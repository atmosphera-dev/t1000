// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_VIEWER_LINK_H_
#define T1000_API_VIEWER_LINK_H_

#include <filesystem>
#include <string>

namespace t1000 {

// The address of the viewer, for the |url| and |token| of the WebSocket. The
// token is in the part that browsers keep to themselves.
std::string ViewerLink(const std::string& url, const std::string& token);

struct FoundViewerLink {
  std::string link;
  std::string error;  // Set if there is no link.
};

// The link to the T1000 of this user, from the file it has written for clients.
FoundViewerLink FindViewerLink(const std::filesystem::path& runtime_directory);

}  // namespace t1000

#endif  // T1000_API_VIEWER_LINK_H_
