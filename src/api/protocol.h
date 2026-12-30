// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_API_PROTOCOL_H_
#define T1000_API_PROTOCOL_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "api/packet.h"
#include "commands/event_bus.h"
#include "commands/json.h"
#include "commands/registry.h"
#include "session/caller.h"

namespace t1000 {

// The messages of the public API, as docs/PUBLIC-API.md describes them.

inline constexpr int64_t kApiVersion = 0;
inline constexpr size_t kMaxApiMessage = size_t{64} << 20;
// Before the hello, when T1000 does not know yet who is there.
inline constexpr size_t kMaxApiHello = size_t{64} << 10;

// How deep the values of a message may be in each other. Reading, copying and
// writing a value takes stack for each level.
inline constexpr size_t kMaxApiDepth = 128;

struct ApiRequest {
  Json id;  // Null if the client wants no answer.
  std::string method;
  Json parameters = Json::object();
};

// What is wrong with a message, and the ID to answer with. Null if there is
// none to be found.
struct ApiMessageProblem {
  Json id;
  CommandError error;
};

std::variant<ApiRequest, ApiMessageProblem> ReadApiRequest(
    std::string_view text);

struct ApiHello {
  std::string name;
  CallerKind kind = CallerKind::kAgent;
};

// The parameters of "hello". A problem if there is no version in common.
std::variant<ApiHello, CommandError> ReadApiHello(const Json& parameters);

// The token in the parameters of "hello". Empty if there is none.
std::string ReadApiHelloToken(const Json& parameters);

// The parameters of "events.subscribe".
std::variant<std::vector<std::string>, CommandError> ReadApiSubscription(
    const Json& parameters);

// The label of a connection. |number| must be new for each.
std::string ApiCallerLabel(const std::string& name, uint64_t number);

CommandResult DescribeApiHello(const std::string& t1000_version,
                               const std::string& label);

// The messages T1000 sends:
std::string ApiAnswer(const Json& id, const CommandResult& result);
std::string ApiEvent(const Event& event);
ApiMessage ApiNotification(const char* method, Json parameters);

// Bytes for a client on the WebSocket, with what they are in front.
ApiPacket BinaryPacket(const Json& description, std::string_view bytes);

// The number that JSON-RPC has for an error.
int ApiErrorNumber(const std::string& code);

CommandError ApiMessageTooLong(size_t limit);

}  // namespace t1000

#endif  // T1000_API_PROTOCOL_H_
