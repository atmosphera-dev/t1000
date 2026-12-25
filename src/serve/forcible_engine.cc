// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "serve/forcible_engine.h"

#include <utility>

namespace t1000 {

ForcibleEngine::ForcibleEngine(std::shared_ptr<Engine> engine)
    : engine_(std::move(engine)) {}

std::shared_ptr<EngineSession> ForcibleEngine::StartSession(
    const EngineSessionOptions& options,
    std::weak_ptr<EngineSessionEvents> events) {
  if (terminated_) {
    return nullptr;
  }
  std::erase_if(sessions_,
                [](const auto& session) { return session.expired(); });
  auto session = engine_->StartSession(options, std::move(events));
  if (session) {
    sessions_.push_back(session);
  }
  return session;
}

bool ForcibleEngine::OffersWriteProtection() const {
  return engine_->OffersWriteProtection();
}

void ForcibleEngine::TerminateAll() {
  terminated_ = true;
  for (const auto& weak : sessions_) {
    if (const auto session = weak.lock()) {
      session->Terminate();
    }
  }
}

}  // namespace t1000
