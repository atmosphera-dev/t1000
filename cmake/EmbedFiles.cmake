# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Writes C++ with the content of files, for src/api/viewer_files.cc:
#   cmake -DOUTPUT=FILE -DDIRECTORY=DIR "-DFILES=a.js,b.js" -P EmbedFiles.cmake

string(REPLACE "," ";" FILES "${FILES}")
set(arrays "")
set(entries "")
set(number 0)
foreach(file IN LISTS FILES)
  file(READ "${DIRECTORY}/${file}" bytes HEX)
  string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
  string(APPEND arrays
    "constexpr unsigned char kContent${number}[] = {${bytes}};\n")
  string(APPEND entries "    {\"${file}\", ViewOf(kContent${number})},\n")
  math(EXPR number "${number} + 1")
endforeach()
file(WRITE "${OUTPUT}" "// Made by cmake/EmbedFiles.cmake.
#include \"api/viewer_files.h\"

namespace t1000 {
namespace {

template <size_t size>
std::string_view ViewOf(const unsigned char (&bytes)[size]) {
  return {reinterpret_cast<const char*>(bytes), size};
}

${arrays}
}  // namespace

const std::vector<ViewerFile>& ViewerFiles() {
  static const std::vector<ViewerFile> files = {
${entries}  };
  return files;
}

}  // namespace t1000
")
