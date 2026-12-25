// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/access.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>

#include "commands/json.h"

namespace t1000 {
namespace {

// Makes |directory| if needed, and makes sure that only its owner can use it.
bool MakePrivateDirectory(const std::filesystem::path& directory) {
  return (mkdir(directory.c_str(), 0700) == 0 || errno == EEXIST) &&
         chmod(directory.c_str(), 0700) == 0;
}

bool WriteAll(int file, std::string_view text) {
  while (!text.empty()) {
    const ssize_t size = write(file, text.data(), text.size());
    if (size < 0) {
      return false;
    }
    text.remove_prefix(size);
  }
  return true;
}

std::string LowerCase(std::string_view text) {
  std::string lower(text);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](char letter) {
    return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32)
                                          : letter;
  });
  return lower;
}

// "box.lan" of "Box.lan:80", and "::1" of "[::1]:80".
std::string HostName(std::string_view host) {
  if (host.starts_with('[')) {
    return LowerCase(host.substr(1, host.find(']') - 1));
  }
  // More than one colon: an IPv6 address without brackets, as in a setting.
  return LowerCase(host.find(':') == host.rfind(':')
                       ? host.substr(0, host.find(':'))
                       : host);
}

// Without the port if it is the usual one, as browsers write it.
std::string OriginName(std::string_view origin) {
  std::string name = LowerCase(origin);
  for (const auto& [scheme, port] :
       {std::pair("http://", ":80"), std::pair("https://", ":443")}) {
    if (name.starts_with(scheme) && name.ends_with(port)) {
      name.resize(name.size() - std::strlen(port));
    }
  }
  return name;
}

bool Contains(const std::vector<std::string>& list, const std::string& text) {
  return std::find(list.begin(), list.end(), text) != list.end();
}

}  // namespace

std::filesystem::path RuntimeDirectory(const char* variable, uid_t user) {
  if (variable && std::filesystem::path(variable).is_absolute()) {
    return variable;
  }
  return "/run/user/" + std::to_string(user);
}

std::unique_ptr<ApiPlace> ApiPlace::Claim(
    const std::filesystem::path& runtime_directory,
    std::string& error) {
  std::filesystem::path directory = runtime_directory / "t1000";
  UniqueFd lock;
  if (MakePrivateDirectory(directory)) {
    lock = UniqueFd(open((directory / "api.lock").c_str(),
                         O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
  }
  if (!lock) {
    error = "cannot use " + directory.string() + ": " + std::strerror(errno) +
            ". Set XDG_RUNTIME_DIR to a directory of your own";
    return nullptr;
  }
  if (flock(lock.get(), LOCK_EX | LOCK_NB) != 0) {
    error =
        errno == EWOULDBLOCK
            ? "another T1000 of this user already offers the public API. Stop "
              "it, or turn off \"api.socket\" and \"api.websocket\" in the "
              "configuration of this one"
            : "cannot lock " + directory.string() + ": " + std::strerror(errno);
    return nullptr;
  }
  return std::unique_ptr<ApiPlace>(
      new ApiPlace(std::move(directory), std::move(lock)));
}

ApiPlace::ApiPlace(std::filesystem::path directory, UniqueFd lock)
    : directory_(std::move(directory)), lock_(std::move(lock)) {
  RemoveFiles();
}

ApiPlace::~ApiPlace() {
  RemoveFiles();
}

void ApiPlace::RemoveFiles() const {
  // If this fails, nobody answers there, which is what clients expect of a
  // T1000 that was killed.
  unlink(socket().c_str());
  unlink(access_file().c_str());
}

std::optional<std::string> ApiPlace::Publish(const std::string& url,
                                             const std::string& token) const {
  const std::filesystem::path unfinished = directory_ / "api.json.new";
  unlink(unfinished.c_str());
  const UniqueFd file(
      open(unfinished.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
  if (!file ||
      !WriteAll(file.get(), ToText({{"url", url}, {"token", token}})) ||
      rename(unfinished.c_str(), access_file().c_str()) != 0) {
    return "cannot write " + access_file().string() + ": " +
           std::strerror(errno);
  }
  return std::nullopt;
}

std::string NewApiToken() {
  unsigned char bytes[32];
  if (getrandom(bytes, sizeof(bytes), 0) != sizeof(bytes)) {
    std::perror("t1000: getrandom");
    std::abort();
  }
  std::string token;
  for (const unsigned char byte : bytes) {
    constexpr char kDigits[] = "0123456789abcdef";
    token += kDigits[byte >> 4];
    token += kDigits[byte & 15];
  }
  return token;
}

std::string ReadApiToken(const std::filesystem::path& file,
                         std::string& error) {
  std::ifstream stream(file);
  std::ostringstream content;
  if (!stream || stream.peek() == EOF || !(content << stream.rdbuf())) {
    error = "cannot read api.websocket.token_file " + file.string() +
            ", or it is empty";
    return "";
  }
  std::string token = content.str();
  while (token.ends_with('\n') || token.ends_with('\r')) {
    token.pop_back();
  }
  if (token.empty() ||
      !std::all_of(token.begin(), token.end(),
                   [](char letter) { return letter > ' ' && letter <= '~'; })) {
    error = "api.websocket.token_file " + file.string() +
            " must hold one line of printable ASCII without spaces";
    return "";
  }
  return token;
}

bool IsSameSecret(std::string_view given, std::string_view secret) {
  volatile unsigned char difference = given.size() != secret.size();
  for (size_t i = 0; i < given.size() && i < secret.size(); ++i) {
    difference = difference | (given[i] ^ secret[i]);
  }
  return difference == 0;
}

WebAccess::WebAccess(const WebSocketOptions& options, std::string token)
    : token_(std::move(token)),
      hosts_({"localhost", "127.0.0.1", "::1", HostName(options.listen)}) {
  for (const std::string& host : options.hosts) {
    hosts_.push_back(HostName(host));
  }
  for (const std::string& origin : options.origins) {
    origins_.push_back(OriginName(origin));
  }
}

bool WebAccess::AllowsHost(std::string_view host) const {
  return Contains(hosts_, HostName(host));
}

bool WebAccess::AllowsOrigin(std::string_view origin,
                             std::string_view host) const {
  const std::string name = OriginName(origin);
  return name == OriginName("http://" + std::string(host)) ||
         Contains(origins_, name);
}

bool WebAccess::HasToken(std::string_view authorization) const {
  constexpr std::string_view kScheme = "bearer ";
  return LowerCase(authorization.substr(0, kScheme.size())) == kScheme &&
         IsSameSecret(authorization.substr(kScheme.size()), token_);
}

}  // namespace t1000
