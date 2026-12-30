// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_ACCESS_H_
#define T1000_API_ACCESS_H_

#include <sys/types.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "api/options.h"
#include "core/unique_fd.h"

namespace t1000 {

// $XDG_RUNTIME_DIR, or the directory systemd gives every user. |variable| is
// null if it is not set.
std::filesystem::path RuntimeDirectory(const char* variable, uid_t user);

// The place of one T1000 among the programs of its user: a private directory
// with the files that clients look for. They are removed with this, and those
// that a killed T1000 left are removed at the start.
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
  // Has the address and the token of the WebSocket.
  std::filesystem::path access_file() const { return directory_ / "api.json"; }

  // Writes the access file in one step. Returns what is wrong, or nothing.
  std::optional<std::string> Publish(const std::string& url,
                                     const std::string& token) const;

 private:
  ApiPlace(std::filesystem::path directory, UniqueFd lock);
  void RemoveFiles() const;

  const std::filesystem::path directory_;
  // Locked as long as this T1000 runs, however it ends. The file stays, because
  // a new one could be locked while the old one still is.
  const UniqueFd lock_;
};

// 256 random bits.
std::string NewApiToken();

// A token somebody chose. Empty if the file has none; |error| then says why,
// without quoting it.
std::string ReadApiToken(const std::filesystem::path& file, std::string& error);

// Takes as long for a nearly right secret as for a wrong one.
bool IsSameSecret(std::string_view given, std::string_view secret);

// Who may open a WebSocket. A web page in the user's browser can try, so what
// the browser says about the page counts.
class WebAccess {
 public:
  WebAccess(const WebSocketOptions& options, std::string token);

  const std::string& token() const { return token_; }

  // |host| is the "Host" header. A web page that got a name of its own to point
  // here would show up with that name.
  bool AllowsHost(std::string_view host) const;
  // |origin| is the "Origin" header. The host must be allowed. Pages that came
  // from there are our own.
  bool AllowsOrigin(std::string_view origin, std::string_view host) const;
  // |authorization| is that header.
  bool HasToken(std::string_view authorization) const;

 private:
  const std::string token_;
  std::vector<std::string> hosts_;
  std::vector<std::string> origins_;
};

}  // namespace t1000

#endif  // T1000_API_ACCESS_H_
