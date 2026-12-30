// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_GRAPHICS_CARD_READER_H_
#define T1000_GRAPHICS_CARD_READER_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/task_queue.h"
#include "core/unique_fd.h"

namespace t1000 {

// A picture in the memory of a graphics card, as Linux programs hand them to
// each other (a dma-buf). 4 bytes for each pixel: blue, green, red and alpha.
struct CardImage {
  struct Plane {
    UniqueFd memory;
    uint32_t stride = 0;
    uint64_t offset = 0;
  };

  uint64_t device = 0;    // The number of the card's render node.
  uint32_t format = 0;    // DRM's code for the order of the bytes.
  uint64_t modifier = 0;  // DRM's code for how the card lays out the pixels.
  int width = 0;
  int height = 0;
  std::vector<Plane> planes;
  // A fence (a sync_file). The picture is finished once it has passed.
  UniqueFd finished;
};

// Whether the image is one that a card may read, and fills |size| bytes of
// ours. The first plane has the pixels. Others belong to how the card packs
// them, and have a size of their own. No plane may go beyond its memory.
bool IsReadable(const CardImage& image, size_t size);

// Copies pictures from one card into our memory, on a thread of its own. The
// card does the work: it copies a picture to where the CPU reads fast.
class CardReader {
 public:
  struct Opened {
    std::shared_ptr<CardReader> reader;  // Null if that failed.
    std::string error;                   // Why.
  };

  // |node| is like "/dev/dri/renderD128". Takes some 100 ms.
  static Opened Open(const std::string& node);
  CardReader(const CardReader&) = delete;
  CardReader& operator=(const CardReader&) = delete;
  ~CardReader();

  const std::string& node() const { return node_; }

  // Fills |size| bytes at |pixels| with the rows from the top, without space
  // between them. False if that failed; a later try may work. Takes some
  // milliseconds. Whoever gave the image may reuse its memory after this. From
  // any thread that may wait.
  bool Read(const CardImage& image, uint8_t* pixels, size_t size);

 private:
  class Context;

  explicit CardReader(std::string node);

  // On the thread:
  std::string OpenContext();
  bool ReadThere(const CardImage& image, uint8_t* pixels, size_t size);

  const std::string node_;
  // Used on the thread only. Null after a failure, until the next try.
  std::unique_ptr<Context> context_;
  std::optional<std::chrono::steady_clock::time_point> failed_;
  CoreThread thread_;
};

}  // namespace t1000

#endif  // T1000_GRAPHICS_CARD_READER_H_
