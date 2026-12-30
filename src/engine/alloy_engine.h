// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_ENGINE_ALLOY_ENGINE_H_
#define T1000_ENGINE_ALLOY_ENGINE_H_

#include <functional>
#include <memory>
#include <string>

#include "core/task_queue.h"
#include "engine/cards.h"
#include "engine/engine.h"

namespace t1000 {

// Sessions are Alloy guest sessions. Check the ABI before the first one.
class AlloyEngine final : public Engine {
 public:
  // |core| runs on the thread that uses this engine.
  // |lists| is a directory that tells what advertisements and trackers are, see
  // "Embedder data directory" of Alloy. Alloy has none itself, so with "" it
  // blocks and hides nothing.
  // |tell| gets lines for people, about graphics cards that are not used.
  explicit AlloyEngine(
      std::shared_ptr<TaskQueue> core,
      std::string lists = "",
      const CardsConfig& cards = {},
      std::function<void(const std::string&)> tell = [](const auto&) {});

  std::shared_ptr<EngineSession> StartSession(
      const EngineSessionOptions& options,
      std::weak_ptr<EngineSessionEvents> events) override;

  bool OffersWriteProtection() const override;

 private:
  const std::shared_ptr<TaskQueue> core_;
  const std::string lists_;
  const std::shared_ptr<Cards> cards_;
};

}  // namespace t1000

#endif  // T1000_ENGINE_ALLOY_ENGINE_H_
