// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/connection.h"

#include <algorithm>
#include <utility>
#include <variant>

#include "api/access.h"
#include "api/live.h"

namespace t1000 {
namespace {

CommandResult FailedWith(const CommandError& error) {
  CommandResult result;
  result.error = error;
  return result;
}

}  // namespace

ApiConnection::ApiConnection(ApiHost& host,
                             ApiCarrier& carrier,
                             std::string token,
                             const OutboxLimits& limits)
    : host_(host),
      carrier_(carrier),
      token_(std::move(token)),
      outbox_(limits) {}

bool ApiConnection::Reads() const {
  return takes_messages_ &&
         (state_ == State::kGreeting || state_ == State::kOpen);
}

size_t ApiConnection::MaxMessage() const {
  return state_ == State::kGreeting ? kMaxApiHello : kMaxApiMessage;
}

void ApiConnection::OnMessage(std::string_view text) {
  if (!Reads()) {
    return;
  }
  auto read = ReadApiRequest(text);
  if (const auto* const problem = std::get_if<ApiMessageProblem>(&read)) {
    return Fail(problem->id, problem->error);
  }
  ApiRequest& request = std::get<ApiRequest>(read);
  if (state_ == State::kGreeting) {
    Greet(request);
  } else {
    Handle(std::move(request));
  }
}

void ApiConnection::OnBadMessage(const std::string& problem) {
  if (Reads()) {
    Fail({}, {"bad-message", problem, {}});
  }
}

void ApiConnection::OnSent() {
  sending_ = false;
  outbox_.Sent();
  SendNext();
}

void ApiConnection::OnClosed() {
  if (std::exchange(state_, State::kClosed) != State::kClosed) {
    host_.OnGone(*this, greeted_ ? &caller_ : nullptr);
  }
}

void ApiConnection::Refuse(const CommandError& error) {
  SendAnswer({}, FailedWith(error));
  Finish();
}

bool ApiConnection::Wants(const Event& event) const {
  return state_ == State::kOpen && MayHear(caller_.kind, event) &&
         std::any_of(prefixes_.begin(), prefixes_.end(),
                     [&event](const std::string& prefix) {
                       return event.name.starts_with(prefix);
                     });
}

void ApiConnection::SendEvent(ApiMessage message) {
  AfterAdding(outbox_.AddEvent(std::move(message)));
}

void ApiConnection::Send(ApiMessage message) {
  if (state_ != State::kEnding && state_ != State::kClosed) {
    AfterAdding(outbox_.AddAnswer(std::move(message)));
  }
}

void ApiConnection::Finish() {
  if (state_ == State::kGreeting || state_ == State::kOpen) {
    state_ = State::kFinishing;
    SendNext();
  }
}

void ApiConnection::Cut() {
  if (state_ != State::kClosed) {
    state_ = State::kEnding;
    carrier_.Cut();
  }
}

void ApiConnection::Greet(const ApiRequest& request) {
  if (request.method != "hello") {
    return Fail(request.id,
                {"hello-first", "The first message must be a \"hello\".", {}});
  }
  if (request.id.is_null()) {
    return Fail({}, {"bad-message", "The \"hello\" needs an \"id\".", {}});
  }
  // Before anything else, so that a stranger learns nothing.
  if (!token_.empty() &&
      !IsSameSecret(ReadApiHelloToken(request.parameters), token_)) {
    return Fail(request.id,
                {"wrong-token",
                 "The \"hello\" needs the right \"token\". Programs of the "
                 "same user find it in $XDG_RUNTIME_DIR/t1000/api.json.",
                 {}});
  }
  const auto read = ReadApiHello(request.parameters);
  if (const auto* const error = std::get_if<CommandError>(&read)) {
    return Fail(request.id, *error);
  }
  const ApiHello& hello = std::get<ApiHello>(read);
  caller_ = {ApiCallerLabel(hello.name, host_.NextNumber()), hello.kind};
  greeted_ = true;
  state_ = State::kOpen;
  Answer(request.id, DescribeApiHello(host_.Version(), caller_.label));
}

void ApiConnection::Handle(ApiRequest request) {
  if (request.method == "hello") {
    return Answer(request.id,
                  Failed("bad-message", "There was a \"hello\" already."));
  }
  if (request.method == "events.subscribe") {
    return Subscribe(request);
  }
  CommandDone done;
  if (!request.id.is_null()) {
    done = [weak = weak_from_this(),
            id = std::move(request.id)](const CommandResult& result) {
      if (const auto connection = weak.lock()) {
        connection->SendAnswer(id, result);
      }
    };
  }
  if (LiveTabs::IsMethod(request.method)) {
    return host_.CallLive(*this, request.method, std::move(request.parameters),
                          std::move(done));
  }
  host_.Call(caller_, request.method, std::move(request.parameters),
             std::move(done));
}

void ApiConnection::Subscribe(const ApiRequest& request) {
  auto read = ReadApiSubscription(request.parameters);
  if (const auto* const error = std::get_if<CommandError>(&read)) {
    return Answer(request.id, FailedWith(*error));
  }
  prefixes_ = std::get<std::vector<std::string>>(std::move(read));
  host_.OnSubscribed();
  Answer(request.id, {});
}

void ApiConnection::Answer(const Json& id, const CommandResult& result) {
  if (!id.is_null()) {
    SendAnswer(id, result);
  }
}

void ApiConnection::Fail(const Json& id, const CommandError& error) {
  SendAnswer(id, FailedWith(error));
  if (state_ == State::kGreeting) {
    Finish();
  }
}

void ApiConnection::SendAnswer(const Json& id, const CommandResult& result) {
  Send(TextMessage(ApiAnswer(id, result)));
}

void ApiConnection::AfterAdding(bool added) {
  if (added) {
    return SendNext();
  }
  host_.Log("cut off " + ToText(Json(caller_.label)) +
            ": it does not read, and too much waits for it");
  Cut();
}

void ApiConnection::SendNext() {
  if (sending_ || state_ == State::kEnding || state_ == State::kClosed) {
    return;
  }
  if (ApiMessage message = outbox_.Take()) {
    sending_ = true;
    carrier_.Send(std::move(message));
  } else if (state_ == State::kFinishing) {
    state_ = State::kEnding;
    carrier_.Finish();
  }
}

}  // namespace t1000
