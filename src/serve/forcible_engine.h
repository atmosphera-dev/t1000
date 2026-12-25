// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_SERVE_FORCIBLE_ENGINE_H_
#define T1000_SERVE_FORCIBLE_ENGINE_H_

#include <memory>
#include <vector>

#include "engine/engine.h"

namespace t1000 {

// Another engine whose sessions can all be ended at once, without waiting for
// pages. Used on the core thread only, like any engine.
class ForcibleEngine final : public Engine {
 public:
  explicit ForcibleEngine(std::shared_ptr<Engine> engine);

  std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions& options,
      std::weak_ptr<EngineSessionEvents> events) override;
  bool OffersWriteProtection() const override;

  // Terminates every session and starts no more. Their OnClosed() follows.
  void TerminateAll();

 private:
  const std::shared_ptr<Engine> engine_;
  std::vector<std::weak_ptr<EngineSession>> sessions_;
  bool terminated_ = false;
};

}  // namespace t1000

#endif  // T1000_SERVE_FORCIBLE_ENGINE_H_
