// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_CERTIFICATES_ADDRESSES_H_
#define T1000_CERTIFICATES_ADDRESSES_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace t1000 {

// An IP address in the form of IPv6. An IPv4 one is mapped into that, so both
// ways to write it are equal.
using IpAddress = std::array<uint8_t, 16>;

// Nothing if |text| is not exactly one address. IPv6 may be in brackets.
std::optional<IpAddress> ParseIpAddress(std::string_view text);

enum class AddressPlace {
  kUnknown,  // It is not an address, or an empty one.
  kThisMachine,
  // Private, link-local and unique local addresses. Not those of this machine.
  kLocalNetwork,
  kElsewhere,
};

AddressPlace PlaceOf(std::string_view address);

}  // namespace t1000

#endif  // T1000_CERTIFICATES_ADDRESSES_H_
