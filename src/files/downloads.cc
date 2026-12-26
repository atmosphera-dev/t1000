// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/downloads.h"

namespace t1000 {

const DownloadInfo* Downloads::Start(const std::string& key,
                                     const std::string& tab,
                                     const DownloadOffer& offer,
                                     uint64_t period) {
  if (!ids_.emplace(key, last_id_ + 1).second) {
    return nullptr;
  }
  DownloadInfo& info = downloads_[++last_id_].info;
  info.id = last_id_;
  info.tab = tab;
  info.offer = offer;
  info.periods.first = info.periods.last = period;
  return &info;
}

bool Downloads::Write(const std::string& key,
                      uint64_t offset,
                      std::string_view bytes) {
  Download* const download = FindRunning(key);
  if (!download) {
    return false;
  }
  // Written so that it cannot overflow.
  if (offset > limit_ || bytes.size() > limit_ - offset) {
    EndAsFailed(*download, DownloadFailure::kTooLarge);
    return false;
  }
  const uint64_t end = offset + bytes.size();
  if (end > download->content.size() && !MakeRoom(*download, end)) {
    return false;
  }
  download->content.Write(offset, bytes);
  download->info.size = download->content.size();
  return true;
}

bool Downloads::Resize(const std::string& key, uint64_t size) {
  Download* const download = FindRunning(key);
  if (!download || !MakeRoom(*download, size)) {
    return false;
  }
  download->content.Resize(size);
  download->info.size = size;
  return true;
}

bool Downloads::Complete(const std::string& key) {
  Download* const download = FindRunning(key);
  if (download) {
    download->info.state = DownloadState::kComplete;
    download->info.periods.last = period_();
  }
  return download;
}

bool Downloads::Fail(const std::string& key, DownloadFailure failure) {
  Download* const download = FindRunning(key);
  if (download) {
    EndAsFailed(*download, failure);
  }
  return download;
}

const DownloadInfo* Downloads::Find(const std::string& key) const {
  const auto found = ids_.find(key);
  return found == ids_.end() ? nullptr : &downloads_.at(found->second).info;
}

std::optional<Periods> Downloads::PeriodsOf(DownloadId id) const {
  const auto found = downloads_.find(id);
  return found == downloads_.end()
             ? std::nullopt
             : std::optional(PeriodsOf(found->second.info));
}

std::string Downloads::Peek(const std::string& key,
                            uint64_t offset,
                            uint64_t size) const {
  const auto found = ids_.find(key);
  return found == ids_.end()
             ? ""
             : downloads_.at(found->second).content.Read(offset, size);
}

std::vector<DownloadInfo> Downloads::List() const {
  std::vector<DownloadInfo> list;
  for (const auto& [id, download] : downloads_) {
    list.push_back(download.info);
    list.back().periods = PeriodsOf(download.info);
  }
  return list;
}

DownloadChunk Downloads::Read(DownloadId id,
                              uint64_t offset,
                              uint64_t size) const {
  DownloadChunk chunk;
  const auto found = downloads_.find(id);
  if (found == downloads_.end()) {
    chunk.error = ReadDownloadError::kUnknownDownload;
    return chunk;
  }
  const Download& download = found->second;
  chunk.is_private = IsPrivate(PeriodsOf(download.info));
  if (download.info.state != DownloadState::kComplete) {
    chunk.error = ReadDownloadError::kNotComplete;
    return chunk;
  }
  chunk.file_size = download.info.size;
  if (offset > chunk.file_size) {
    chunk.error = ReadDownloadError::kBadOffset;
    return chunk;
  }
  chunk.bytes = download.content.Read(offset, size);
  return chunk;
}

const DownloadInfo* Downloads::Cancel(DownloadId id) {
  const auto found = downloads_.find(id);
  if (found == downloads_.end() ||
      found->second.info.state != DownloadState::kRunning) {
    return nullptr;
  }
  EndAsFailed(found->second, DownloadFailure::kCancelled);
  return &found->second.info;
}

bool Downloads::Remove(DownloadId id) {
  const auto found = downloads_.find(id);
  if (found == downloads_.end()) {
    return false;
  }
  used_ -= found->second.content.size();
  downloads_.erase(found);
  std::erase_if(ids_, [id](const auto& entry) { return entry.second == id; });
  return true;
}

void Downloads::Clear() {
  downloads_.clear();
  ids_.clear();
  used_ = 0;
}

Periods Downloads::PeriodsOf(const DownloadInfo& info) const {
  // One that is still running gets more in this period.
  return info.state == DownloadState::kRunning
             ? Periods{info.periods.first, period_()}
             : info.periods;
}

Downloads::Download* Downloads::FindRunning(const std::string& key) {
  const auto found = ids_.find(key);
  if (found == ids_.end()) {
    return nullptr;
  }
  Download& download = downloads_.at(found->second);
  return download.info.state == DownloadState::kRunning ? &download : nullptr;
}

// Books |size| bytes for the download instead of what it has now, or fails it.
bool Downloads::MakeRoom(Download& download, uint64_t size) {
  const uint64_t others = used_ - download.content.size();
  if (size > limit_ - others) {
    EndAsFailed(download, DownloadFailure::kTooLarge);
    return false;
  }
  used_ = others + size;
  return true;
}

void Downloads::EndAsFailed(Download& download, DownloadFailure failure) {
  used_ -= download.content.size();
  download.content = ByteStore();
  download.info.size = 0;
  download.info.state = DownloadState::kFailed;
  download.info.periods.last = period_();
  download.info.failure = failure;
}

}  // namespace t1000
