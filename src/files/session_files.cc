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
      downloads_(download_limit, callbacks_.period),
      clipboard_{{ClipboardBuffer::kCopyPaste, {}},
                 {ClipboardBuffer::kSelection, {}}} {}

std::vector<DownloadInfo> SessionFiles::ListDownloads(
    const Caller& caller) const {
  std::vector<DownloadInfo> list = downloads_.List();
  std::erase_if(list, [&caller](const DownloadInfo& info) {
    return !MayFind(caller, info.periods);
  });
  return list;
}

DownloadChunk SessionFiles::ReadDownload(const Caller& caller,
                                         DownloadId download,
                                         uint64_t offset,
                                         uint64_t size) const {
  if (!Finds(caller, download)) {
    return {.error = ReadDownloadError::kUnknownDownload, .bytes = ""};
  }
  return downloads_.Read(download, offset, size);
}

bool SessionFiles::RemoveDownload(const Caller& caller, DownloadId download) {
  if (!Finds(caller, download)) {
    return false;
  }
  if (const auto running = downloads_.Cancel(download)) {
    TellDownloadEnded(*running);
  }
  return downloads_.Remove(download);
}

std::vector<PickerInfo> SessionFiles::ListPickers(const Caller& caller) const {
  std::vector<PickerInfo> list;
  for (const auto& [id, picker] : pickers_) {
    if (MayFind(caller, picker.info.periods)) {
      list.push_back(picker.info);
    }
  }
  return list;
}

std::optional<PickerError> SessionFiles::AnswerPicker(
    const Caller& caller,
    PickerId picker,
    std::vector<UploadFile> files) {
  const Picker* const found = FindPicker(caller, picker);
  if (!found) {
    return PickerError::kUnknownPicker;
  }
  Details details = DescribeFiles(files);
  const PickedFilesResult picked =
      MakePickedFiles(found->info.offer.kind, std::move(files));
  if (!picked.error) {
    if (caller.kind == CallerKind::kAgent) {
      OnActed(found->view, false);
    }
    TakePicker(picker, "answered", std::move(details)).answer(picked.files);
  }
  return picked.error;
}

bool SessionFiles::IsPrivatePicker(PickerId picker) const {
  const auto found = pickers_.find(picker);
  return found != pickers_.end() && IsPrivate(found->second.info.periods);
}

bool SessionFiles::RefusePicker(const Caller& caller, PickerId picker) {
  const Picker* const found = FindPicker(caller, picker);
  if (!found) {
    return false;
  }
  if (caller.kind == CallerKind::kAgent) {
    OnActed(found->view, false);
  }
  TakePicker(picker, "refused").answer(std::nullopt);
  return true;
}

ClipboardView SessionFiles::ReadClipboard(const Caller& caller) const {
  const Buffer& buffer = clipboard_.at(ClipboardBuffer::kCopyPaste);
  return {MayFind(caller, buffer.periods) ? &buffer.contents : nullptr,
          IsPrivate(buffer.periods)};
}

std::optional<ClipboardError> SessionFiles::WriteClipboard(
    const Caller& caller,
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
    SetClipboard(ClipboardBuffer::kCopyPaste, std::move(contents), Now(),
                 caller.kind == CallerKind::kAgent);
  }
  return std::nullopt;
}

void SessionFiles::EmptyPrivateClipboard() {
  for (const auto& [name, buffer] : clipboard_) {
    if (IsPrivate(buffer.periods)) {
      SetClipboard(name, {}, Now());
    }
  }
}

void SessionFiles::AddTab(EngineViewId view, const std::string& tab) {
  tabs_[view] = {tab};
}

void SessionFiles::OnActed(EngineViewId view, bool by_person) {
  const auto tab = tabs_.find(view);
  if (tab == tabs_.end()) {
    return;
  }
  tab->second.person_was_last = by_person;
  if (!by_person) {
    tab->second.last_agents_act = ++agents_acts_;
  }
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
    buffer.periods = {};
    ++buffer.version;
  }
}

bool SessionFiles::OnDownload(EngineViewId view,
                              const std::string& download,
                              const DownloadOffer& offer) {
  if (ended_) {
    return false;
  }
  const DownloadInfo* const info = downloads_.Start(
      download, TabOf(view), offer, callbacks_.period_of(view));
  if (info) {
    Tell("download.started", info->tab, DescribeDownload(*info), info->periods);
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
  const uint64_t now = callbacks_.period_of(view);
  picker.info = {last_picker_, TabOf(view), offer, {now, now}};
  picker.view = view;
  picker.request = request;
  picker.answer = std::move(answer);
  Tell("filepicker.opened", picker.info.tab,
       {{"picker", std::to_string(last_picker_)},
        {"kind", std::string(KindName(offer.kind))},
        {"accept", Join(offer.accept)}},
       picker.info.periods);
}

void SessionFiles::OnFilePickerGone(EngineViewId view, uint64_t request) {
  for (const auto& [id, picker] : pickers_) {
    if (picker.view == view && picker.request == request) {
      TakePicker(id, "gone");
      return;
    }
  }
}

std::optional<CopyStart> SessionFiles::OnClipboardOffer(
    EngineViewId view,
    const ClipboardOffer& offer) {
  if (ended_) {
    return std::nullopt;
  }
  if (offer.size > kClipboardLimit - arriving_) {
    // Pages write the other buffer whenever something is selected.
    if (offer.buffer == ClipboardBuffer::kCopyPaste) {
      Details details = DescribeOffer(offer);
      details["reason"] = "too-large";
      TellOf(view, "clipboard.refused", std::move(details));
    }
    return std::nullopt;
  }
  arriving_ += offer.size;
  return CopyStart{callbacks_.period_of(view), agents_acts_};
}

bool SessionFiles::OnClipboardWrite(EngineViewId view,
                                    const ClipboardOffer& offer,
                                    ClipboardContents contents,
                                    const CopyStart& start) {
  arriving_ -= offer.size;
  // It belongs to the period in which it began. If that is over, so is what the
  // clipboard had from it, and another person may be here by now.
  if (ended_ || start.period != callbacks_.period()) {
    return false;
  }
  if (offer.buffer == ClipboardBuffer::kCopyPaste) {
    TellOf(view, "clipboard.written", DescribeOffer(offer));
  }
  SetClipboard(offer.buffer, std::move(contents), start);
  return true;
}

void SessionFiles::OnClipboardLost(const ClipboardOffer& offer) {
  arriving_ -= offer.size;
}

void SessionFiles::OnClipboardRead(EngineViewId view,
                                   ClipboardBuffer buffer,
                                   const std::string& format) {
  const Buffer& source = clipboard_.at(buffer);
  const auto& formats = Clipboard(view, buffer).formats;
  const auto found = formats.find(format);
  if (found != formats.end()) {
    Tell("clipboard.read", TabOf(view),
         {{"format", format}, {"size", std::to_string(found->second.size())}},
         IsPrivate(source.periods) ? source.periods : PeriodsNow(view));
  }
}

const ClipboardContents& SessionFiles::Clipboard(EngineViewId view,
                                                 ClipboardBuffer buffer) const {
  static const ClipboardContents kNothing;
  const Buffer& source = clipboard_.at(buffer);
  return MayPaste(view, source) ? source.contents : kNothing;
}

uint64_t SessionFiles::ClipboardVersion(EngineViewId view,
                                        ClipboardBuffer buffer) const {
  const Buffer& source = clipboard_.at(buffer);
  // Two for each, since a page can get nothing first and then the contents.
  return 2 * source.version + (MayPaste(view, source) ? 1 : 0);
}

void SessionFiles::OnAnswered(EngineViewId view, std::string_view answer) {
  if (!ended_) {
    TellOf(view, answer, {});
  }
}

std::string SessionFiles::TabOf(EngineViewId view) const {
  const auto found = tabs_.find(view);
  return found == tabs_.end() ? "" : found->second.handle;
}

void SessionFiles::TellOf(EngineViewId view,
                          std::string_view kind,
                          Details details) {
  Tell(kind, TabOf(view), std::move(details), PeriodsNow(view));
}

Periods SessionFiles::PeriodsNow(EngineViewId view) const {
  const uint64_t now = callbacks_.period_of(view);
  return {now, now};
}

void SessionFiles::Tell(std::string_view kind,
                        const std::string& tab,
                        Details details,
                        const Periods& periods) {
  callbacks_.notice({std::string(kind), tab, std::move(details),
                     PeriodToTell(periods, callbacks_.period())});
}

bool SessionFiles::Finds(const Caller& caller, DownloadId download) const {
  const auto periods = downloads_.PeriodsOf(download);
  return periods && MayFind(caller, *periods);
}

std::string SessionFiles::TabOfPicker(const Caller& caller,
                                      PickerId picker) const {
  const Picker* const found = FindPicker(caller, picker);
  return found ? found->info.tab : "";
}

const SessionFiles::Picker* SessionFiles::FindPicker(const Caller& caller,
                                                     PickerId picker) const {
  const auto found = pickers_.find(picker);
  return found != pickers_.end() && MayFind(caller, found->second.info.periods)
             ? &found->second
             : nullptr;
}

CopyStart SessionFiles::Now() const {
  return {callbacks_.period(), agents_acts_};
}

bool SessionFiles::MayPaste(EngineViewId view, const Buffer& buffer) const {
  if (!IsPrivate(buffer.periods) || buffer.is_from_agent) {
    return true;
  }
  const auto tab = tabs_.find(view);
  return tab != tabs_.end() && tab->second.person_was_last &&
         tab->second.last_agents_act <= buffer.agents_acts;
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
  Tell("download.ended", info.tab, std::move(details), info.periods);
}

SessionFiles::Picker SessionFiles::TakePicker(PickerId id,
                                              std::string_view state,
                                              Details details) {
  const auto found = pickers_.find(id);
  Picker picker = std::move(found->second);
  pickers_.erase(found);
  details["picker"] = std::to_string(id);
  details["state"] = state;
  Tell("filepicker.ended", picker.info.tab, std::move(details),
       picker.info.periods);
  return picker;
}

void SessionFiles::SetClipboard(ClipboardBuffer name,
                                ClipboardContents contents,
                                const CopyStart& start,
                                bool is_from_agent) {
  Buffer& buffer = clipboard_.at(name);
  buffer.contents = std::move(contents);
  buffer.periods = {start.period, start.period};
  buffer.is_from_agent = is_from_agent;
  buffer.agents_acts = start.agents_acts;
  ++buffer.version;
  callbacks_.clipboard_changed();
}

}  // namespace t1000
