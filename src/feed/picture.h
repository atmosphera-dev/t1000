// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FEED_PICTURE_H_
#define T1000_FEED_PICTURE_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "engine/session_clock.h"

namespace t1000 {

enum class Surface {
  kPage,
  kDropDown,  // The open list of a <select>, which is not part of the page's.
};

struct PictureInfo {
  Surface surface = Surface::kPage;
  uint64_t document = 0;
  // Grows whenever the view changes its size, page or drop-down list.
  uint64_t generation = 0;
  uint64_t sequence = 0;         // Grows with every picture of the surface.
  uint64_t capture_time_us = 0;  // On the session's own clock.
  // On the same clock: it shows the page as it was then or later. Drawing it
  // takes a moment, so this is a little earlier.
  uint64_t begin_time_us = 0;
  // For the same time on this machine's clock. Null if the engine has none.
  std::shared_ptr<const SessionClock> clock = {};
  int width = 0;  // In pixels, like the height.
  int height = 0;
  size_t stride = 0;  // Bytes from one row to the next.
  double scale = 1;   // Pixels for each CSS pixel.
};

// Fills |size| bytes at |pixels|. False if that failed.
using PixelReader = std::function<bool(uint8_t* pixels, size_t size)>;

class PictureBuffer;

// One picture in memory of our own. It never changes and may be read on any
// thread. Whoever holds it may do so for as long as they like: that costs its
// memory and nothing else.
class Picture {
 public:
  Picture(std::string tab,
          const PictureInfo& info,
          std::shared_ptr<const PictureBuffer> buffer);
  Picture(const Picture&) = delete;
  Picture& operator=(const Picture&) = delete;
  ~Picture();

  const std::string& tab() const { return tab_; }
  const PictureInfo& info() const { return info_; }
  // Rows from the top, 4 bytes for each pixel: blue, green, red and alpha, with
  // the colors already multiplied by alpha.
  const uint8_t* pixels() const;
  size_t size() const { return info_.stride * info_.height; }

 private:
  const std::string tab_;
  const PictureInfo info_;
  const std::shared_ptr<const PictureBuffer> buffer_;
};

// Makes one tab's pictures. Their memory comes back here when the last holder
// lets go. A few buffers of the size used last wait for the next picture, and
// everything else is freed. The pictures may outlive the pool.
class PicturePool {
 public:
  explicit PicturePool(std::string tab);
  PicturePool(const PicturePool&) = delete;
  PicturePool& operator=(const PicturePool&) = delete;
  ~PicturePool();

  // Null if |info| does not describe a picture, there is no memory, or |read|
  // fails. |read| is called at once, with nothing locked.
  std::shared_ptr<const Picture> Copy(const PictureInfo& info,
                                      const PixelReader& read);

  struct Usage {
    size_t held = 0;   // Buffers of pictures that somebody holds.
    size_t spare = 0;  // Buffers that wait.
  };
  Usage usage() const;

  static constexpr size_t kMaxSpare = 3;

 private:
  class Buffers;

  const std::string tab_;
  const std::shared_ptr<Buffers> buffers_;
};

}  // namespace t1000

#endif  // T1000_FEED_PICTURE_H_
