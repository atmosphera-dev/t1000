// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "files/session_files.h"

#include <algorithm>
#include <utility>

namespace t1000 {
namespace {

std::string Join(const std::vector<std::string>& words) {
  std::string text;
  for (const std::string& word : words) {
    text += (text.empty() ? "" : ", ") + word;
  }
  return text;
}

std::string_view FailureName(DownloadFailure failure) {
  switch (failure) {
    case DownloadFailure::kTooLarge:
      return "too-large";
    case DownloadFailure::kInterrupted:
      return "interrupted";
    case DownloadFailure::kCancelled:
      return "cancelled";
    case DownloadFailure::kPageGone:
      return "page-gone";
  }
  return "";
}

std::string_view KindName(PickerKind kind) {
  switch (kind) {
    case PickerKind::kFile:
      return "file";
    case PickerKind::kFiles:
      return "files";
    case PickerKind::kFolder:
      return "folder";
  }
  return "";
}

std::map<std::string, std::string> DescribeDownload(const DownloadInfo& info) {
  return {{"download", std::to_string(info.id)},
          {"name", info.offer.name},
          {"type", info.offer.type}};
}

std::map<std::string, std::string> DescribeFiles(
    const std::vector<UploadFile>& files) {
  std::vector<std::string> names;
  uint64_t size = 0;
  for (const UploadFile& file : files) {
    names.push_back(file.name);
    size += file.content.size();
  }
  return {{"names", Join(names)},
          {"files", std::to_string(files.size())},
          {"size", std::to_string(size)}};
}

std::map<std::string, std::string> DescribeOffer(const ClipboardOffer& offer) {
  return {{"formats", Join(offer.formats)},
          {"size", std::to_string(offer.size)}};
}

uint64_t SizeOf(const ClipboardContents& contents) {
  uint64_t size = 0;
  for (const auto& [format, bytes] : contents.formats) {
    size += bytes.size();
  }
  return size;
}

bool IsFormatName(const std::string& name) {
  return !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
    return c > 0 && static_cast<unsigned char>(c) < 0x80;
  });
}

}  // namespace

SessionFiles::SessionFiles(uint64_t download_limit, Callbacks callbacks)
    : callbacks_(std::move(callbacks)),
      downloads_(download_limit),
      clipboard_{{ClipboardBuffer::kCopyPaste, {}},
                 {ClipboardBuffer::kSelection, {}}} {}

bool SessionFiles::RemoveDownload(DownloadId download) {
  if (const auto running = downloads_.Cancel(download)) {
    TellDownloadEnded(*running);
  }
  return downloads_.Remove(download);
}

std::vector<PickerInfo> SessionFiles::ListPickers() const {
  std::vector<PickerInfo> list;
  for (const auto& [id, picker] : pickers_) {
    list.push_back(picker.info);
  }
  return list;
}

std::optional<PickerError> SessionFiles::AnswerPicker(
    PickerId picker,
    std::vector<UploadFile> files) {
  const auto found = pickers_.find(picker);
  if (found == pickers_.end()) {
    return PickerError::kUnknownPicker;
  }
  Details details = DescribeFiles(files);
  const PickedFilesResult picked =
      MakePickedFiles(found->second.info.offer.kind, std::move(files));
  if (!picked.error) {
    TakePicker(picker, "answered", std::move(details)).answer(picked.files);
  }
  return picked.error;
}

bool SessionFiles::RefusePicker(PickerId picker) {
  if (!pickers_.contains(picker)) {
    return false;
  }
  TakePicker(picker, "refused").answer(std::nullopt);
  return true;
}

std::optional<ClipboardError> SessionFiles::WriteClipboard(
    ClipboardContents contents) {
  for (const auto& [format, bytes] : contents.formats) {
    if (!IsFormatName(format)) {
      return ClipboardError::kBadFormat;
    }
  }
  if (SizeOf(contents) > kClipboardLimit) {
    return ClipboardError::kTooLarge;
  }
  if (!ended_) {
    SetClipboard(ClipboardBuffer::kCopyPaste, std::move(contents));
  }
  return std::nullopt;
}

void SessionFiles::AddTab(EngineViewId view, const std::string& tab) {
  tabs_[view] = tab;
}

void SessionFiles::RemoveTab(EngineViewId view) {
  std::vector<PickerId> waiting;
  for (const auto& [id, picker] : pickers_) {
    if (picker.view == view) {
      waiting.push_back(id);
    }
  }
  for (const PickerId id : waiting) {
    TakePicker(id, "gone");
  }
  // The engine reports the end of its downloads by itself.
  tabs_.erase(view);
}

void SessionFiles::End() {
  ended_ = true;
  tabs_.clear();
  downloads_.Clear();
  pickers_.clear();
  for (auto& [name, buffer] : clipboard_) {
    buffer.contents = {};
    ++buffer.version;
  }
}

bool SessionFiles::OnDownload(EngineViewId view,
                              const std::string& download,
                              const DownloadOffer& offer) {
  if (ended_) {
    return false;
  }
  const DownloadInfo* const info =
      downloads_.Start(download, TabOf(view), offer);
  if (info) {
    Tell("download.started", info->tab, DescribeDownload(*info));
  }
  return info;
}

bool SessionFiles::OnDownloadBytes(const std::string& download,
                                   uint64_t offset,
                                   std::string_view bytes) {
  const bool running = DownloadSize(download).has_value();
  return running &&
         AfterStep(download, downloads_.Write(download, offset, bytes));
}

bool SessionFiles::OnDownloadResized(const std::string& download,
                                     uint64_t size) {
  const bool running = DownloadSize(download).has_value();
  return running && AfterStep(download, downloads_.Resize(download, size));
}

bool SessionFiles::OnDownloadComplete(const std::string& download) {
  const bool completed = downloads_.Complete(download);
  if (completed) {
    TellDownloadEnded(*downloads_.Find(download));
  }
  return completed;
}

void SessionFiles::OnDownloadFailed(const std::string& download,
                                    DownloadFailure failure) {
  if (downloads_.Fail(download, failure)) {
    TellDownloadEnded(*downloads_.Find(download));
  }
}

std::optional<uint64_t> SessionFiles::DownloadSize(
    const std::string& download) const {
  const DownloadInfo* const info = downloads_.Find(download);
  return info && info->state == DownloadState::kRunning
             ? std::optional(info->size)
             : std::nullopt;
}

std::string SessionFiles::DownloadBytes(const std::string& download,
                                        uint64_t offset,
                                        uint64_t size) const {
  return downloads_.Peek(download, offset, size);
}

void SessionFiles::OnFilePicker(EngineViewId view,
                                uint64_t request,
                                const PickerOffer& offer,
                                PickerAnswer answer) {
  if (ended_ || !tabs_.contains(view)) {
    return answer(std::nullopt);
  }
  Picker& picker = pickers_[++last_picker_];
  picker.info = {last_picker_, TabOf(view), offer};
  picker.view = view;
  picker.request = request;
  picker.answer = std::move(answer);
  Tell("filepicker.opened", picker.info.tab,
       {{"picker", std::to_string(last_picker_)},
        {"kind", std::string(KindName(offer.kind))},
        {"accept", Join(offer.accept)}});
}

void SessionFiles::OnFilePickerGone(EngineViewId view, uint64_t request) {
  for (const auto& [id, picker] : pickers_) {
    if (picker.view == view && picker.request == request) {
      TakePicker(id, "gone");
      return;
    }
  }
}

bool SessionFiles::OnClipboardOffer(EngineViewId view,
                                    const ClipboardOffer& offer) {
  if (ended_) {
    return false;
  }
  if (offer.size > kClipboardLimit - arriving_) {
    // Pages write the other buffer whenever something is selected.
    if (offer.buffer == ClipboardBuffer::kCopyPaste) {
      Details details = DescribeOffer(offer);
      details["reason"] = "too-large";
      Tell("clipboard.refused", TabOf(view), std::move(details));
    }
    return false;
  }
  arriving_ += offer.size;
  return true;
}

void SessionFiles::OnClipboardWrite(EngineViewId view,
                                    const ClipboardOffer& offer,
                                    ClipboardContents contents) {
  arriving_ -= offer.size;
  if (ended_) {
    return;
  }
  if (offer.buffer == ClipboardBuffer::kCopyPaste) {
    Tell("clipboard.written", TabOf(view), DescribeOffer(offer));
  }
  SetClipboard(offer.buffer, std::move(contents));
}

void SessionFiles::OnClipboardLost(const ClipboardOffer& offer) {
  arriving_ -= offer.size;
}

void SessionFiles::OnClipboardRead(EngineViewId view,
                                   ClipboardBuffer buffer,
                                   const std::string& format) {
  const ClipboardContents& contents = Clipboard(buffer);
  const auto found = contents.formats.find(format);
  if (found != contents.formats.end()) {
    Tell("clipboard.read", TabOf(view),
         {{"format", format}, {"size", std::to_string(found->second.size())}});
  }
}

const ClipboardContents& SessionFiles::Clipboard(ClipboardBuffer buffer) const {
  return clipboard_.at(buffer).contents;
}

uint64_t SessionFiles::ClipboardVersion(ClipboardBuffer buffer) const {
  return clipboard_.at(buffer).version;
}

void SessionFiles::OnAnswered(EngineViewId view, std::string_view answer) {
  if (!ended_) {
    Tell(answer, TabOf(view), {});
  }
}

std::string SessionFiles::TabOf(EngineViewId view) const {
  const auto found = tabs_.find(view);
  return found == tabs_.end() ? "" : found->second;
}

void SessionFiles::Tell(std::string_view kind,
                        const std::string& tab,
                        Details details) {
  callbacks_.notice({std::string(kind), tab, std::move(details)});
}

bool SessionFiles::AfterStep(const std::string& download, bool worked) {
  if (!worked) {
    TellDownloadEnded(*downloads_.Find(download));
  }
  return worked;
}

void SessionFiles::TellDownloadEnded(const DownloadInfo& info) {
  Details details = DescribeDownload(info);
  details["state"] = info.failure ? "failed" : "complete";
  details["size"] = std::to_string(info.size);
  if (info.failure) {
    details["reason"] = FailureName(*info.failure);
  }
  Tell("download.ended", info.tab, std::move(details));
}

SessionFiles::Picker SessionFiles::TakePicker(PickerId id,
                                              std::string_view state,
                                              Details details) {
  const auto found = pickers_.find(id);
  Picker picker = std::move(found->second);
  pickers_.erase(found);
  details["picker"] = std::to_string(id);
  details["state"] = state;
  Tell("filepicker.ended", picker.info.tab, std::move(details));
  return picker;
}

void SessionFiles::SetClipboard(ClipboardBuffer name,
                                ClipboardContents contents) {
  Buffer& buffer = clipboard_.at(name);
  buffer.contents = std::move(contents);
  ++buffer.version;
  callbacks_.clipboard_changed();
}

}  // namespace t1000
