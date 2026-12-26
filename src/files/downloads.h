// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_FILES_DOWNLOADS_H_
#define T1000_FILES_DOWNLOADS_H_

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/page_requests.h"
#include "files/byte_store.h"
#include "session/periods.h"

namespace t1000 {

// Counts up from 1 in each session.
using DownloadId = uint64_t;

enum class DownloadState { kRunning, kComplete, kFailed };

struct DownloadInfo {
  DownloadId id = 0;
  std::string tab;
  DownloadOffer offer;
  DownloadState state = DownloadState::kRunning;
  std::optional<DownloadFailure> failure;
  uint64_t size = 0;  // What has arrived. A failed download keeps nothing.
  Periods periods;    // From its start to its end, or until now.
};

enum class ReadDownloadError {
  kUnknownDownload,
  kNotComplete,  // It is still running, or has failed.
  kBadOffset,    // Beyond the end.
};

struct DownloadChunk {
  std::optional<ReadDownloadError> error;
  std::string bytes;
  uint64_t file_size = 0;
  bool is_private = false;  // See IsPrivate().
};

// The downloads of one session, in memory. Engines name them by a key.
class Downloads {
 public:
  // All of them together never hold more than |limit| bytes. |period| tells the
  // one the session is in.
  Downloads(uint64_t limit, std::function<uint64_t()> period)
      : limit_(limit), period_(std::move(period)) {}
  Downloads(const Downloads&) = delete;
  Downloads& operator=(const Downloads&) = delete;

  // Null if there was one with this key. It has begun in |period|.
  const DownloadInfo* Start(const std::string& key,
                            const std::string& tab,
                            const DownloadOffer& offer,
                            uint64_t period);

  // These do nothing and return false unless the download is running. One that
  // would go over the limit has failed after the call.
  bool Write(const std::string& key, uint64_t offset, std::string_view bytes);
  bool Resize(const std::string& key, uint64_t size);
  bool Complete(const std::string& key);
  bool Fail(const std::string& key, DownloadFailure failure);

  // Null if there is none.
  const DownloadInfo* Find(const std::string& key) const;
  // Nothing if there is none.
  std::optional<Periods> PeriodsOf(DownloadId id) const;
  // Whatever is there, also while the download is running.
  std::string Peek(const std::string& key,
                   uint64_t offset,
                   uint64_t size) const;

  std::vector<DownloadInfo> List() const;  // The oldest first.
  // At most |size| bytes. Fewer mean that this is the end.
  DownloadChunk Read(DownloadId id, uint64_t offset, uint64_t size) const;

  // Fails a running download as cancelled. Null if it is not running.
  const DownloadInfo* Cancel(DownloadId id);
  // Forgets the download, whatever its state. The engine's calls for it are
  // then in vain. False if there is none.
  bool Remove(DownloadId id);
  // Forgets everything.
  void Clear();

 private:
  struct Download {
    DownloadInfo info;
    ByteStore content;
  };

  Periods PeriodsOf(const DownloadInfo& info) const;
  Download* FindRunning(const std::string& key);
  bool MakeRoom(Download& download, uint64_t size);
  void EndAsFailed(Download& download, DownloadFailure failure);

  const uint64_t limit_;
  const std::function<uint64_t()> period_;
  uint64_t used_ = 0;
  DownloadId last_id_ = 0;
  std::map<DownloadId, Download> downloads_;
  std::map<std::string, DownloadId> ids_;  // By the engine's key.
};

}  // namespace t1000

#endif  // T1000_FILES_DOWNLOADS_H_
