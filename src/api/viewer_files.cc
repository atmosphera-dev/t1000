// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/viewer_files.h"

namespace t1000 {

// "connect-src" is for the WebSocket: 'self' stands for ws: and wss: as well.
const std::string_view kViewerPolicy =
    "default-src 'none'; script-src 'self'; style-src 'self'; "
    "img-src 'self'; connect-src 'self'; base-uri 'none'; form-action 'none'; "
    "frame-ancestors 'none'";

const ViewerFile* FindViewerFile(std::string_view path) {
  if (!path.starts_with('/')) {
    return nullptr;
  }
  const std::string_view name = path == "/" ? "index.html" : path.substr(1);
  for (const ViewerFile& file : ViewerFiles()) {
    if (file.name == name) {
      return &file;
    }
  }
  return nullptr;
}

std::string_view ContentTypeOf(std::string_view name) {
  if (name.ends_with(".html")) {
    return "text/html; charset=utf-8";
  }
  if (name.ends_with(".js")) {
    return "text/javascript; charset=utf-8";
  }
  if (name.ends_with(".css")) {
    return "text/css; charset=utf-8";
  }
  if (name.ends_with(".png")) {
    return "image/png";
  }
  return "text/plain; charset=utf-8";
}

}  // namespace t1000
