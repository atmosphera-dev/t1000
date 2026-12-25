// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "feed/picture.h"

#include <sys/mman.h>

#include <mutex>
#include <utility>
#include <vector>

namespace t1000 {
namespace {

bool IsPicture(const PictureInfo& info) {
  return info.width > 0 && info.height > 0 &&
         info.stride >= static_cast<size_t>(info.width) * 4;
}

}  // namespace

// Memory straight from the kernel: it is large, and the heap might keep it.
class PictureBuffer {
 public:
  explicit PictureBuffer(size_t size)
      : size_(size),
        memory_(mmap(nullptr,
                     size,
                     PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS,
                     -1,
                     0)) {}
  PictureBuffer(const PictureBuffer&) = delete;
  PictureBuffer& operator=(const PictureBuffer&) = delete;
  ~PictureBuffer() {
    if (valid()) {
      munmap(memory_, size_);
    }
  }

  bool valid() const { return memory_ != MAP_FAILED; }
  size_t size() const { return size_; }
  uint8_t* bytes() const { return static_cast<uint8_t*>(memory_); }

 private:
  const size_t size_;
  void* const memory_;
};

Picture::Picture(std::string tab,
                 const PictureInfo& info,
                 std::shared_ptr<const PictureBuffer> buffer)
    : tab_(std::move(tab)), info_(info), buffer_(std::move(buffer)) {}

Picture::~Picture() = default;

const uint8_t* Picture::pixels() const {
  return buffer_->bytes();
}

class PicturePool::Buffers final
    : public std::enable_shared_from_this<PicturePool::Buffers> {
 public:
  // A buffer that comes back when its last holder lets go, or null.
  std::shared_ptr<PictureBuffer> Take(size_t size) {
    std::unique_ptr<PictureBuffer> buffer = TakeSpare(size);
    if (!buffer) {
      buffer = std::make_unique<PictureBuffer>(size);
    }
    if (!buffer->valid()) {
      return nullptr;
    }
    {
      std::lock_guard lock(mutex_);
      ++held_;
    }
    return std::shared_ptr<PictureBuffer>(
        buffer.release(), [pool = weak_from_this()](PictureBuffer* returned) {
          std::unique_ptr<PictureBuffer> owned(returned);
          if (const auto alive = pool.lock()) {
            alive->PutBack(std::move(owned));
          }
        });
  }

  Usage usage() const {
    std::lock_guard lock(mutex_);
    return {held_, spare_.size()};
  }

 private:
  std::unique_ptr<PictureBuffer> TakeSpare(size_t size) {
    std::vector<std::unique_ptr<PictureBuffer>> useless;
    std::lock_guard lock(mutex_);
    if (size != size_) {
      size_ = size;
      useless.swap(spare_);
    }
    if (spare_.empty()) {
      return nullptr;
    }
    std::unique_ptr<PictureBuffer> buffer = std::move(spare_.back());
    spare_.pop_back();
    return buffer;
  }

  void PutBack(std::unique_ptr<PictureBuffer> buffer) {
    std::lock_guard lock(mutex_);
    --held_;
    if (buffer->size() == size_ && spare_.size() < kMaxSpare) {
      spare_.push_back(std::move(buffer));
    }
  }

  mutable std::mutex mutex_;
  // Everything below is guarded by |mutex_|.
  size_t size_ = 0;  // Of the picture made last.
  size_t held_ = 0;
  std::vector<std::unique_ptr<PictureBuffer>> spare_;  // All of |size_|.
};

PicturePool::PicturePool(std::string tab)
    : tab_(std::move(tab)), buffers_(std::make_shared<Buffers>()) {}

PicturePool::~PicturePool() = default;

std::shared_ptr<const Picture> PicturePool::Copy(const PictureInfo& info,
                                                 const PixelReader& read) {
  if (!IsPicture(info)) {
    return nullptr;
  }
  const size_t size = info.stride * info.height;
  std::shared_ptr<PictureBuffer> buffer = buffers_->Take(size);
  if (!buffer || !read(buffer->bytes(), size)) {
    return nullptr;
  }
  return std::make_shared<Picture>(tab_, info, std::move(buffer));
}

PicturePool::Usage PicturePool::usage() const {
  return buffers_->usage();
}

}  // namespace t1000
