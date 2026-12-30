// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/protocol.h"

#include <algorithm>
#include <utility>

#include "api/frames.h"

namespace t1000 {
namespace {

ApiMessageProblem BadMessage(Json id, std::string message) {
  return {std::move(id), {"bad-message", std::move(message), {}}};
}

CommandError BadParameter(const std::string& field, std::string message) {
  return {"bad-parameters", std::move(message), {{"field", field}}};
}

CommandError NotAnObject() {
  return {"bad-parameters", "The parameters must be an object.", {}};
}

bool IsId(const Json& json) {
  return json.is_string() || json.is_number_integer();
}

bool IsListOf(const Json& json, bool (Json::*is_kind)() const noexcept) {
  return json.is_array() &&
         std::all_of(json.begin(), json.end(), [is_kind](const Json& element) {
           return (element.*is_kind)();
         });
}

// Whether values in |text|, which should be JSON, are more than |limit| deep in
// each other. Looks at the text, because a parsed value is too late.
bool IsNestedDeeperThan(std::string_view text, size_t limit) {
  size_t depth = 0;
  bool in_string = false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char character = text[i];
    if (character == '"') {
      in_string = !in_string;
    } else if (in_string) {
      i += character == '\\';  // What follows does not end the string.
    } else if (character == '[' || character == '{') {
      if (++depth > limit) {
        return true;
      }
    } else if ((character == ']' || character == '}') && depth > 0) {
      --depth;
    }
  }
  return false;
}

// The problem with what a client says about its versions, or nothing.
std::optional<CommandError> FindVersionProblem(const Json& versions) {
  if (!IsListOf(versions, &Json::is_number_integer)) {
    return BadParameter("versions",
                        "\"versions\" must be the list of protocol versions "
                        "the client speaks, like [0].");
  }
  if (std::find(versions.begin(), versions.end(), Json(kApiVersion)) ==
      versions.end()) {
    return CommandError{
        "unsupported-version",
        "This T1000 speaks version " + std::to_string(kApiVersion) +
            " of the protocol. Use a client and a T1000 that fit together.",
        {{"versions", {kApiVersion}}}};
  }
  return std::nullopt;
}

}  // namespace

std::variant<ApiRequest, ApiMessageProblem> ReadApiRequest(
    std::string_view text) {
  if (IsNestedDeeperThan(text, kMaxApiDepth)) {
    return BadMessage({}, "The message has values that are more than " +
                              std::to_string(kMaxApiDepth) +
                              " levels deep in each other.");
  }
  auto json = ParseJson(text);
  if (!json) {
    return ApiMessageProblem{
        {}, {"not-json", "The message is not one JSON value in UTF-8.", {}}};
  }
  if (!json->is_object()) {
    return BadMessage({}, "A message must be an object.");
  }
  ApiRequest request;
  if (json->contains("id")) {
    if (!IsId((*json)["id"])) {
      return BadMessage({}, "\"id\" must be a string or an integer.");
    }
    request.id = (*json)["id"];
  }
  const Json method = json->value("method", Json());
  if (!method.is_string()) {
    return BadMessage(request.id,
                      "\"method\" must be there and must be a string.");
  }
  request.method = method;
  if (json->contains("params")) {
    request.parameters = std::move((*json)["params"]);
  }
  return request;
}

std::variant<ApiHello, CommandError> ReadApiHello(const Json& parameters) {
  if (!parameters.is_object()) {
    return NotAnObject();
  }
  if (auto problem = FindVersionProblem(parameters.value("versions", Json()))) {
    return *std::move(problem);
  }
  const Json name = parameters.value("name", Json());
  if (!name.is_string() || name == "") {
    return BadParameter("name",
                        "\"name\" must say what to call the client, in a "
                        "string that is not empty.");
  }
  const Json kind = parameters.value("kind", Json());
  if (kind != "agent" && kind != "person") {
    return BadParameter("kind", "\"kind\" must be \"agent\" or \"person\".");
  }
  return ApiHello{name,
                  kind == "person" ? CallerKind::kPerson : CallerKind::kAgent};
}

std::string ReadApiHelloToken(const Json& parameters) {
  const Json token =
      parameters.is_object() ? parameters.value("token", Json()) : Json();
  return token.is_string() ? token.get<std::string>() : "";
}

std::variant<std::vector<std::string>, CommandError> ReadApiSubscription(
    const Json& parameters) {
  if (!parameters.is_object()) {
    return NotAnObject();
  }
  const Json prefixes = parameters.value("prefixes", Json());
  if (!IsListOf(prefixes, &Json::is_string)) {
    return BadParameter("prefixes",
                        "\"prefixes\" must be a list of strings, like "
                        "[\"session.\", \"tab.\"].");
  }
  return prefixes.get<std::vector<std::string>>();
}

std::string ApiCallerLabel(const std::string& name, uint64_t number) {
  return name + " #" + std::to_string(number);
}

CommandResult DescribeApiHello(const std::string& t1000_version,
                               const std::string& label) {
  CommandResult result;
  result.value = {{"version", kApiVersion},
                  {"unstable", true},
                  {"t1000", t1000_version},
                  {"features", {"commands", "events", "pictures", "input"}},
                  {"caller", label}};
  return result;
}

std::string ApiAnswer(const Json& id, const CommandResult& result) {
  Json message = {{"jsonrpc", "2.0"}, {"id", id}};
  if (!result.error) {
    message["result"] = result.value;
    return ToText(message);
  }
  Json data = {{"code", result.error->code}};
  if (!result.error->details.is_null()) {
    data["details"] = result.error->details;
  }
  if (!result.error->events.is_null()) {
    data["events"] = result.error->events;
  }
  message["error"] = {{"code", ApiErrorNumber(result.error->code)},
                      {"message", result.error->message},
                      {"data", std::move(data)}};
  return ToText(message);
}

std::string ApiEvent(const Event& event) {
  return ToText({{"jsonrpc", "2.0"},
                 {"method", "event"},
                 {"params", {{"name", event.name}, {"data", event.data}}}});
}

ApiMessage ApiNotification(const char* method, Json parameters) {
  return TextMessage(ToText({{"jsonrpc", "2.0"},
                             {"method", method},
                             {"params", std::move(parameters)}}));
}

ApiPacket BinaryPacket(const Json& description, std::string_view bytes) {
  const std::string text = ToText(description);
  const auto length = FrameHeader(text.size());
  ApiPacket packet;
  packet.binary = true;
  packet.data.reserve(length.size() + text.size() + bytes.size());
  packet.data.append(length.begin(), length.end());
  packet.data.append(text).append(bytes);
  return packet;
}

int ApiErrorNumber(const std::string& code) {
  if (code == "not-json") {
    return -32700;
  }
  if (code == "bad-message") {
    return -32600;
  }
  if (code == "unknown-command") {
    return -32601;
  }
  return code == "bad-parameters" ? -32602 : -32000;
}

CommandError ApiMessageTooLong(size_t limit) {
  return {"too-long",
          "The message is longer than the " + std::to_string(limit) +
              " bytes allowed here.",
          {}};
}

}  // namespace t1000
