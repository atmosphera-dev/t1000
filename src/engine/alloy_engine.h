// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ALLOY_ENGINE_H_
#define T1000_ENGINE_ALLOY_ENGINE_H_

#include <memory>

#include "core/task_queue.h"
#include "engine/engine.h"

namespace t1000 {

// Sessions are Alloy guest sessions. Check the ABI before the first one.
class AlloyEngine final : public Engine {
 public:
  // |core| runs on the thread that uses this engine.
  explicit AlloyEngine(std::shared_ptr<TaskQueue> core);

  std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions& options,
      std::weak_ptr<EngineSessionEvents> events) override;

  bool OffersWriteProtection() const override;

 private:
  const std::shared_ptr<TaskQueue> core_;
};

}  // namespace t1000

#endif  // T1000_ENGINE_ALLOY_ENGINE_H_
