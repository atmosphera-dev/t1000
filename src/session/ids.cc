// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "session/ids.h"

#include <sys/random.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace t1000 {
namespace {

HandleBytes RandomBytes() {
  HandleBytes bytes;
  ssize_t size;
  do {
    size = getrandom(bytes.data(), bytes.size(), 0);
  } while (size < 0 && errno == EINTR);
  // The kernel never gives fewer bytes for a request this small. Without random
  // numbers, handles would be guessable, so there is no way to go on.
  if (size != static_cast<ssize_t>(bytes.size())) {
    std::perror("t1000: getrandom");
    std::abort();
  }
  return bytes;
}

}  // namespace

std::string FormatHandle(std::string_view prefix, const HandleBytes& bytes) {
  constexpr char kHex[] = "0123456789abcdef";
  std::string handle(prefix);
  for (const uint8_t byte : bytes) {
    handle += kHex[byte >> 4];
    handle += kHex[byte & 15];
  }
  return handle;
}

std::string NewSessionHandle() {
  return FormatHandle("s-", RandomBytes());
}

std::string NewTabHandle() {
  return FormatHandle("t-", RandomBytes());
}

std::string NewPopupHandle() {
  return FormatHandle("p-", RandomBytes());
}

std::string NewLoginHandle() {
  return FormatHandle("l-", RandomBytes());
}

std::string NewDialogHandle() {
  return FormatHandle("d-", RandomBytes());
}

uint64_t NewSeed() {
  uint64_t number = 0;
  for (const uint8_t byte : RandomBytes()) {
    number = number << 8 | byte;
  }
  return 1 + number % 999'999'999;
}

}  // namespace t1000
