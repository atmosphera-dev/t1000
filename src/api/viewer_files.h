// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_VIEWER_FILES_H_
#define T1000_API_VIEWER_FILES_H_

#include <cstddef>
#include <string_view>
#include <vector>

namespace t1000 {

// A file of viewer/. All of them are in this program, and none is a secret.
struct ViewerFile {
  std::string_view name;  // Like "session.js".
  std::string_view content;
};

// Those that T1000 serves, as CMakeLists.txt names them.
const std::vector<ViewerFile>& ViewerFiles();

// The one for |path|, as in "/session.js". "/" is the page itself. Null if
// there is none.
const ViewerFile* FindViewerFile(std::string_view path);

// The "Content-Type" for a file of this name.
std::string_view ContentTypeOf(std::string_view name);

// The "Content-Security-Policy" of the viewer: nothing from elsewhere, no
// scripts or styles in the page, and no other page around it.
extern const std::string_view kViewerPolicy;

}  // namespace t1000

#endif  // T1000_API_VIEWER_FILES_H_
