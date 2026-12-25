// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_ACCESS_H_
#define T1000_API_ACCESS_H_

#include <sys/types.h>

#include <filesystem>
#include <memory>
#include <string>

#include "api/unique_fd.h"

namespace t1000 {

// $XDG_RUNTIME_DIR, or the directory systemd gives every user. |variable| is
// null if it is not set.
std::filesystem::path RuntimeDirectory(const char* variable, uid_t user);

// The place of one T1000 among the programs of its user: a private directory
// with the files that clients look for. They are removed with this.
class ApiPlace {
 public:
  // Null if it cannot be used, or another T1000 has it. |error| then says why.
  static std::unique_ptr<ApiPlace> Claim(
      const std::filesystem::path& runtime_directory,
      std::string& error);
  ApiPlace(const ApiPlace&) = delete;
  ApiPlace& operator=(const ApiPlace&) = delete;
  ~ApiPlace();

  std::filesystem::path socket() const { return directory_ / "api.sock"; }

 private:
  ApiPlace(std::filesystem::path directory, UniqueFd lock);

  const std::filesystem::path directory_;
  // Locked as long as this T1000 runs, however it ends. The file stays, because
  // a new one could be locked while the old one still is.
  const UniqueFd lock_;
};

}  // namespace t1000

#endif  // T1000_API_ACCESS_H_
