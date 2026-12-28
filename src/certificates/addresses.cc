// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "certificates/addresses.h"

#include <arpa/inet.h>

#include <algorithm>
#include <string>

namespace t1000 {
namespace {

constexpr IpAddress kLoopbackV6 = {0, 0, 0, 0, 0, 0, 0, 0,
                                   0, 0, 0, 0, 0, 0, 0, 1};

struct Range {
  IpAddress start;
  int bits;
};

constexpr IpAddress MappedV4(uint8_t a, uint8_t b) {
  return {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, a, b, 0, 0};
}

constexpr Range kLoopbackV4 = {MappedV4(127, 0), 96 + 8};

constexpr Range kLocalNetworks[] = {
    {MappedV4(10, 0), 96 + 8},
    {MappedV4(172, 16), 96 + 12},
    {MappedV4(192, 168), 96 + 16},
    {MappedV4(169, 254), 96 + 16},
    {{0xfe, 0x80}, 10},
    {{0xfc}, 7},
};

bool IsIn(const IpAddress& address, const Range& range) {
  const int bytes = range.bits / 8;
  const int rest = range.bits % 8;
  if (!std::equal(address.begin(), address.begin() + bytes,
                  range.start.begin())) {
    return false;
  }
  const int mask = 0xff << (8 - rest) & 0xff;
  return rest == 0 || (address[bytes] & mask) == (range.start[bytes] & mask);
}

}  // namespace

std::optional<IpAddress> ParseIpAddress(std::string_view text) {
  const bool in_brackets = text.starts_with('[') && text.ends_with(']');
  if (in_brackets) {
    text = text.substr(1, text.size() - 2);
  }
  // inet_pton() stops at a NUL byte.
  if (text.find('\0') != std::string_view::npos) {
    return std::nullopt;
  }
  const std::string terminated(text);
  IpAddress address{};
  if (inet_pton(AF_INET6, terminated.c_str(), address.data()) == 1) {
    return address;
  }
  address = MappedV4(0, 0);
  if (!in_brackets &&
      inet_pton(AF_INET, terminated.c_str(), address.data() + 12) == 1) {
    return address;
  }
  return std::nullopt;
}

AddressPlace PlaceOf(std::string_view address) {
  const auto parsed = ParseIpAddress(address);
  if (!parsed) {
    return AddressPlace::kUnknown;
  }
  if (*parsed == kLoopbackV6 || IsIn(*parsed, kLoopbackV4)) {
    return AddressPlace::kThisMachine;
  }
  return std::any_of(std::begin(kLocalNetworks), std::end(kLocalNetworks),
                     [&](const Range& range) { return IsIn(*parsed, range); })
             ? AddressPlace::kLocalNetwork
             : AddressPlace::kElsewhere;
}

}  // namespace t1000
