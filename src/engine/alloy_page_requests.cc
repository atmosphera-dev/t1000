// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine/alloy_page_requests.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <utility>
#include <vector>

#include "include/alloy/alloy_guest_integration.h"
#include "include/cef_parser.h"

namespace t1000 {
namespace {

// Who acts, for Alloy's receipts.
constexpr const char* kSource = "t1000";

// Alloy's name for files in a clipboard. We do not keep those.
constexpr const char* kFilesFormat = "@files";

uint64_t NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int64_t NowUnixMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

CefRefPtr<CefBinaryValue> ToBinary(const std::string& bytes) {
  CefRefPtr<CefBinaryValue> binary;
  if (!bytes.empty()) {  // Alloy takes null for no bytes.
    binary = CefBinaryValue::Create(bytes.data(), bytes.size());
  }
  return binary;
}

std::string ToString(const CefRefPtr<CefBinaryValue>& binary) {
  std::string bytes(binary ? binary->GetSize() : 0, '\0');
  if (binary) {
    binary->GetData(bytes.data(), bytes.size(), 0);
  }
  return bytes;
}

// Runs actions with the receiver of the requests, on the core thread.
class Link {
 public:
  Link(std::shared_ptr<TaskQueue> core, std::weak_ptr<PageRequests> requests)
      : core_(std::move(core)), requests_(std::move(requests)) {}

  // If the core or the receiver is gone, |action| is only destroyed. Alloy then
  // takes a request it held as refused.
  void Post(std::function<void(PageRequests&)> action) const {
    core_->Post([requests = requests_, action = std::move(action)] {
      if (const auto alive = requests.lock()) {
        action(*alive);
      }
    });
  }

 private:
  const std::shared_ptr<TaskQueue> core_;
  const std::weak_ptr<PageRequests> requests_;
};

// Hands over the bytes of one AlloyGuestData, or nothing if they are not to be
// had any more.
class DataReader final : public AlloyGuestDataHandler {
 public:
  using Done = std::function<void(std::optional<std::string>)>;

  static void ReadAll(const CefRefPtr<AlloyGuestData>& data, const Done& done) {
    if (!data || !data->Read(0, data->GetSize(), new DataReader(done))) {
      done(std::nullopt);
    }
  }

  explicit DataReader(Done done) : done_(std::move(done)) {}
  DataReader(const DataReader&) = delete;
  DataReader& operator=(const DataReader&) = delete;

  void OnRead(bool success, uint64_t, CefRefPtr<CefBinaryValue> data) override {
    done_(success ? std::optional(ToString(data)) : std::nullopt);
  }

 private:
  const Done done_;

  IMPLEMENT_REFCOUNTING(DataReader);
};

// Files for a page. Alloy calls these objects on the view's integration thread,
// and nothing in them changes, so they do without the core thread.

class PageFile final : public AlloyGuestFile {
 public:
  PageFile(std::shared_ptr<const PickedFile> file,
           std::vector<CefString> ancestors,
           int64_t modified)
      : file_(std::move(file)),
        ancestors_(std::move(ancestors)),
        modified_(modified) {
    std::vector<CefString> path = ancestors_;
    path.push_back(identity_);
    for (const auto& child : file_->children) {
      children_.push_back(new PageFile(child, path, modified_));
    }
  }
  PageFile(const PageFile&) = delete;
  PageFile& operator=(const PageFile&) = delete;

  CefString GetIdentifier() override { return identity_; }
  void GetAncestorIdentifiers(std::vector<CefString>& ids) override {
    ids = ancestors_;
  }
  CefString GetName() override { return file_->name; }
  bool IsDirectory() override { return file_->is_folder; }
  bool CanRead() override { return true; }
  bool CanWrite() override { return false; }
  uint64_t GetSize() override { return file_->content.size(); }
  int64_t GetModifiedTimeMs() override { return modified_; }
  CefString GetMimeType() override { return file_->type; }

  void OnOperation(CefRefPtr<AlloyGuestFileOperation> operation) override {
    const std::string kind = operation->GetKind();
    if (kind == "stat") {
      operation->Complete();
    } else if (kind == "read") {
      Read(*operation);
    } else if (kind == "permission") {
      operation->CompleteRelation(!operation->GetWritePermission(), {});
    } else if (kind == "entries" && file_->is_folder) {
      operation->CompleteEntries({children_.begin(), children_.end()});
    } else if (kind.starts_with("child-")) {
      FindChild(*operation, kind);
    } else if (kind == "compare" || kind == "resolve") {
      Relate(*operation, kind == "compare");
    } else {
      operation->Fail("denied");
    }
  }

 private:
  void Read(AlloyGuestFileOperation& operation) {
    if (file_->is_folder ||
        operation.GetExpectedModifiedTimeMs() != modified_) {
      operation.Fail("failed");
      return;
    }
    const uint64_t offset =
        std::min<uint64_t>(operation.GetOffset(), file_->content.size());
    operation.CompleteRead(
        ToBinary(file_->content.substr(offset, operation.GetLength())));
  }

  void FindChild(AlloyGuestFileOperation& operation, const std::string& kind) {
    const std::string name = operation.GetName();
    for (const auto& child : children_) {
      if (child->file_->name != name) {
        continue;
      }
      if (kind == "child-file" && child->file_->is_folder) {
        operation.Fail("not-file");
      } else if (kind == "child-directory" && !child->file_->is_folder) {
        operation.Fail("not-directory");
      } else {
        operation.CompleteEntries({child});
      }
      return;
    }
    operation.Fail(operation.GetCreate() ? "denied" : "not-found");
  }

  void Relate(AlloyGuestFileOperation& operation, bool same) {
    const CefRefPtr<AlloyGuestFile> other = operation.GetDestination();
    const std::string wanted = other ? other->GetIdentifier().ToString() : "";
    std::vector<CefString> path;
    const bool related =
        same ? identity_.ToString() == wanted : FindPath(wanted, path);
    operation.CompleteRelation(related, path);
  }

  // Appends the names that lead from here to |identity|.
  bool FindPath(const std::string& identity,
                std::vector<CefString>& path) const {
    if (identity_.ToString() == identity) {
      return true;
    }
    for (const auto& child : children_) {
      path.push_back(child->file_->name);
      if (child->FindPath(identity, path)) {
        return true;
      }
      path.pop_back();
    }
    return false;
  }

  const std::shared_ptr<const PickedFile> file_;
  const CefString identity_ = AlloyCreateGuestFileIdentity();
  const std::vector<CefString> ancestors_;  // The root first.
  const int64_t modified_;
  std::vector<CefRefPtr<PageFile>> children_;

  IMPLEMENT_REFCOUNTING(PageFile);
};

// Tells when the last file object of a download is gone. If the download has
// not ended by then, it never will: its page went away.
class DownloadLease {
 public:
  DownloadLease(Link link, std::string download)
      : link_(std::move(link)), download_(std::move(download)) {}
  DownloadLease(const DownloadLease&) = delete;
  DownloadLease& operator=(const DownloadLease&) = delete;
  ~DownloadLease() {
    link_.Post([download = download_](PageRequests& requests) {
      requests.OnDownloadFailed(download, DownloadFailure::kPageGone);
    });
  }

  const Link& link() const { return link_; }
  const std::string& download() const { return download_; }

 private:
  const Link link_;
  const std::string download_;
};

// Where a download goes: first the destination, and from "open-write" on, a
// second object that takes the bytes. Alloy calls it on the view's integration
// thread, one operation at a time.
class DownloadFile final : public AlloyGuestFile {
 public:
  DownloadFile(std::shared_ptr<const DownloadLease> lease,
               std::string name,
               bool takes_bytes)
      : lease_(std::move(lease)),
        name_(std::move(name)),
        takes_bytes_(takes_bytes) {}
  DownloadFile(const DownloadFile&) = delete;
  DownloadFile& operator=(const DownloadFile&) = delete;

  CefString GetIdentifier() override { return identity_; }
  void GetAncestorIdentifiers(std::vector<CefString>& ids) override {
    ids.clear();
  }
  CefString GetName() override { return name_; }
  bool IsDirectory() override { return false; }
  bool CanRead() override { return true; }
  bool CanWrite() override { return true; }
  uint64_t GetSize() override { return size_; }
  int64_t GetModifiedTimeMs() override { return modified_; }
  CefString GetMimeType() override { return ""; }

  void OnOperation(CefRefPtr<AlloyGuestFileOperation> operation) override {
    const std::string kind = operation->GetKind();
    if (!takes_bytes_) {
      if (kind == "open-write") {
        operation->CompleteEntries({new DownloadFile(lease_, name_, true)});
      } else {
        operation->Fail("denied");
      }
    } else if (kind == "write") {
      Write(operation);
    } else if (kind == "stat") {
      Stat(operation);
    } else if (kind == "read") {
      Read(operation);
    } else if (kind == "truncate" || kind == "close" || kind == "abort") {
      Change(operation, kind);
    } else {
      operation->Fail("denied");
    }
  }

 private:
  using Operation = CefRefPtr<AlloyGuestFileOperation>;

  static void Acknowledge(const Operation& operation, bool worked) {
    if (worked) {
      operation->Complete();
    } else {
      operation->Fail("failed");
    }
  }

  void Write(const Operation& operation) {
    DataReader::ReadAll(
        operation->GetData(),
        [lease = lease_, operation](std::optional<std::string> bytes) {
          if (!bytes) {
            operation->Fail("failed");
            return;
          }
          lease->link().Post(
              [download = lease->download(), operation,
               content = std::move(*bytes)](PageRequests& requests) {
                Acknowledge(operation,
                            requests.OnDownloadBytes(
                                download, operation->GetOffset(), content));
              });
        });
  }

  // Alloy asks for the size on its own thread after the acknowledgement.
  void Stat(const Operation& operation) {
    const CefRefPtr<DownloadFile> self = this;
    lease_->link().Post([self, operation](PageRequests& requests) {
      const auto size = requests.DownloadSize(self->lease_->download());
      self->size_ = size.value_or(0);
      Acknowledge(operation, size.has_value());
    });
  }

  // Only a download that goes on after an interruption reads.
  void Read(const Operation& operation) {
    lease_->link().Post(
        [download = lease_->download(), operation](PageRequests& requests) {
          operation->CompleteRead(ToBinary(requests.DownloadBytes(
              download, operation->GetOffset(), operation->GetLength())));
        });
  }

  void Change(const Operation& operation, const std::string& kind) {
    lease_->link().Post([download = lease_->download(), operation,
                         kind](PageRequests& requests) {
      if (kind == "abort") {
        requests.OnDownloadFailed(download, DownloadFailure::kCancelled);
        operation->Complete();
      } else if (kind == "close") {
        Acknowledge(operation, requests.OnDownloadComplete(download));
      } else {
        Acknowledge(operation, requests.OnDownloadResized(
                                   download, operation->GetLength()));
      }
    });
  }

  const std::shared_ptr<const DownloadLease> lease_;
  const std::string name_;
  const bool takes_bytes_;
  const CefString identity_ = AlloyCreateGuestFileIdentity();
  const int64_t modified_ = NowUnixMs();
  std::atomic<uint64_t> size_{0};

  IMPLEMENT_REFCOUNTING(DownloadFile);
};

ClipboardBuffer BufferOf(AlloyGuestClipboardRequest& request) {
  return request.GetBuffer() == 1 ? ClipboardBuffer::kSelection
                                  : ClipboardBuffer::kCopyPaste;
}

// The formats we keep, by their index in the request, and their size.
std::vector<size_t> FormatsToKeep(AlloyGuestClipboardRequest& request) {
  std::vector<size_t> formats;
  for (size_t i = 0; i < request.GetFormatCount(); ++i) {
    if (request.GetFormatName(i) != kFilesFormat && request.GetData(i)) {
      formats.push_back(i);
    }
  }
  return formats;
}

ClipboardOffer OfferOf(AlloyGuestClipboardRequest& request) {
  ClipboardOffer offer;
  offer.buffer = BufferOf(request);
  for (const size_t i : FormatsToKeep(request)) {
    offer.formats.push_back(request.GetFormatName(i));
    offer.size = AddSizes(offer.size, request.GetData(i)->GetSize());
  }
  return offer;
}

// Collects the formats a page writes to the clipboard, one after the other.
// Keeps itself until it is done.
class ClipboardWrite : public std::enable_shared_from_this<ClipboardWrite> {
 public:
  using Request = CefRefPtr<AlloyGuestClipboardRequest>;
  // Nothing if the page took the contents away.
  using Done = std::function<void(std::optional<ClipboardContents>)>;

  ClipboardWrite(Request request, Done done)
      : request_(std::move(request)),
        formats_(FormatsToKeep(*request_)),
        done_(std::move(done)) {
    contents_.source_url = request_->GetSourceUrl();
  }

  void ReadNext() {
    if (next_ == formats_.size()) {
      done_(std::move(contents_));
      return;
    }
    DataReader::ReadAll(
        request_->GetData(formats_[next_]),
        [self = shared_from_this()](std::optional<std::string> bytes) {
          if (!bytes) {
            self->done_(std::nullopt);
            return;
          }
          const std::string format =
              self->request_->GetFormatName(self->formats_[self->next_++]);
          self->contents_.formats[format] = std::move(*bytes);
          self->ReadNext();
        });
  }

 private:
  const Request request_;
  const std::vector<size_t> formats_;
  const Done done_;
  ClipboardContents contents_;
  size_t next_ = 0;
};

void AnswerClipboardRead(AlloyGuestClipboardRequest& request,
                         const ClipboardContents& contents,
                         const std::string& format) {
  const auto found = contents.formats.find(format);
  if (found == contents.formats.end()) {
    request.CompleteRead(nullptr, "", 0, 0);
    return;
  }
  // The part of the HTML that was copied: all of it. In UTF-16 units.
  const size_t end =
      format == "text/html" ? CefString(found->second).length() : 0;
  request.CompleteRead(ToBinary(found->second), contents.source_url, 0,
                       static_cast<uint32_t>(end));
}

// Runs on the core thread.
void AnswerClipboardQuestion(PageRequests& requests,
                             EngineViewId view,
                             AlloyGuestClipboardRequest& request) {
  const ClipboardBuffer buffer = BufferOf(request);
  if (request.IsSequenceQuery()) {
    request.CompleteSequence(
        ClipboardSequence(requests.ClipboardVersion(view, buffer)));
    return;
  }
  const ClipboardContents& contents = requests.Clipboard(view, buffer);
  const std::string format = request.GetRequestedFormat();
  if (format != "@types") {
    AnswerClipboardRead(request, contents, format);
    requests.OnClipboardRead(view, buffer, format);
    return;
  }
  std::vector<CefString> formats;
  for (const auto& [name, bytes] : contents.formats) {
    formats.emplace_back(name);
  }
  request.CompleteTypes(formats);
}

// Alloy calls it on a thread of the view's own.
class IntegrationBridge final : public AlloyGuestIntegrationHandler {
 public:
  IntegrationBridge(Link link, EngineViewId view, AlloyDialogs dialogs)
      : link_(std::move(link)), view_(view), dialogs_(std::move(dialogs)) {}
  IntegrationBridge(const IntegrationBridge&) = delete;
  IntegrationBridge& operator=(const IntegrationBridge&) = delete;

  void OnFileSelection(CefRefPtr<AlloyGuestFileSelection> request) override {
    const std::string mode = request->GetMode();
    if (mode == "download") {
      return OfferDownload(request);
    }
    if (const auto kind = PickerKindFor(mode)) {
      return OfferPicker(request, *kind);
    }
    request->Deny();
    if (mode == "save") {
      TellAnswered(kSavePickerRefused);
    }
  }

  void OnDownloadProgress(const CefString& id,
                          const CefString& state,
                          int64_t,
                          int64_t) override {
    if (state == "interrupted") {
      FailDownload(id, DownloadFailure::kInterrupted);
    } else if (state == "cancelled") {
      FailDownload(id, DownloadFailure::kCancelled);
    }
  }

  void OnClipboardRequest(
      CefRefPtr<AlloyGuestClipboardRequest> request) override {
    if (request->IsPermissionQuery()) {
      link_.Post([view = view_, request](PageRequests& requests) {
        request->CompletePermission(true);
        requests.OnAnswered(view, kClipboardAllowed);
      });
    } else if (request->IsWrite()) {
      TakeClipboard(request);
    } else {
      link_.Post([view = view_, request](PageRequests& requests) {
        AnswerClipboardQuestion(requests, view, *request);
      });
    }
  }

  void OnMenuRequest(CefRefPtr<AlloyGuestMenuRequest> request) override {
    request->Cancel(kSource, NowUs());
    TellAnswered(kMenuRefused);
  }

  void OnDragRequest(CefRefPtr<AlloyGuestDragRequest> request) override {
    request->Finish(request->GetStartX(), request->GetStartY(),
                    DRAG_OPERATION_NONE, kSource, NowUs());
    TellAnswered(kDragRefused);
  }

  // The tab keeps its size, so the page fills that.
  void OnFullscreenRequest(
      CefRefPtr<AlloyGuestFullscreenRequest> request) override {
    link_.Post([view = view_, request](PageRequests& requests) {
      request->Decide(true, kSource, NowUs());
      requests.OnAnswered(view, kFullscreenAllowed);
    });
  }

  void OnDialogRequest(CefRefPtr<AlloyGuestDialogRequest> request) override {
    dialogs_.opened(request);
  }

  void OnRequestEnded(uint64_t request, const CefString&) override {
    dialogs_.ended(request);
    link_.Post([view = view_, request](PageRequests& requests) {
      requests.OnFilePickerGone(view, request);
    });
  }

  void OnFullscreenChanged(uint64_t, uint64_t, bool) override {}
  void OnDragOperationChanged(int, uint64_t) override {}
  void OnUnavailable() override {}
  void OnClosed() override {}

 private:
  void TellAnswered(std::string_view answer) {
    link_.Post([view = view_, answer](PageRequests& requests) {
      requests.OnAnswered(view, answer);
    });
  }

  void FailDownload(const std::string& id, DownloadFailure failure) {
    link_.Post([id, failure](PageRequests& requests) {
      requests.OnDownloadFailed(id, failure);
    });
  }

  void OfferDownload(const CefRefPtr<AlloyGuestFileSelection>& request) {
    DownloadOffer offer;
    offer.name = request->GetSuggestedName();
    offer.type = TypeForName(offer.name);
    offer.url = request->GetSourceUrl();
    link_.Post([link = link_, view = view_, request,
                offer = std::move(offer)](PageRequests& requests) {
      const std::string id = request->GetDownloadId();
      if (!requests.OnDownload(view, id, offer)) {
        request->Deny();
        return;
      }
      const auto lease = std::make_shared<DownloadLease>(link, id);
      request->Complete({new DownloadFile(lease, offer.name, false)}, kSource,
                        NowUs());
    });
  }

  void OfferPicker(const CefRefPtr<AlloyGuestFileSelection>& request,
                   PickerKind kind) {
    PickerOffer offer;
    offer.kind = kind;
    offer.title = request->GetTitle();
    offer.origin = request->GetRequestingOrigin();
    for (size_t i = 0; i < request->GetAcceptTypeCount(); ++i) {
      offer.accept.push_back(request->GetAcceptType(i));
    }
    link_.Post([view = view_, request,
                offer = std::move(offer)](PageRequests& requests) {
      requests.OnFilePicker(
          view, request->GetId(), offer,
          [request](const std::optional<PickedFiles>& files) {
            if (!files) {
              request->Deny();
              return;
            }
            std::vector<CefRefPtr<AlloyGuestFile>> selected;
            for (const auto& file : *files) {
              selected.push_back(
                  new PageFile(file, std::vector<CefString>(), NowUnixMs()));
            }
            request->Complete(selected, kSource, NowUs());
          });
    });
  }

  // Asks before any of it is in our memory.
  void TakeClipboard(const CefRefPtr<AlloyGuestClipboardRequest>& request) {
    link_.Post([link = link_, view = view_, request,
                offer = OfferOf(*request)](PageRequests& requests) {
      if (const auto start = requests.OnClipboardOffer(view, offer)) {
        FetchClipboard(link, view, request, offer, *start);
      } else {
        request->Deny();
      }
    });
  }

  static void FetchClipboard(
      const Link& link,
      EngineViewId view,
      const CefRefPtr<AlloyGuestClipboardRequest>& request,
      const ClipboardOffer& offer,
      const CopyStart& start) {
    std::make_shared<ClipboardWrite>(
        request,
        [link, view, request, offer,
         start](std::optional<ClipboardContents> contents) {
          link.Post([view, request, offer, start,
                     contents = std::move(contents)](PageRequests& requests) {
            if (!contents) {
              requests.OnClipboardLost(offer);
              request->Deny();
            } else if (requests.OnClipboardWrite(view, offer, *contents,
                                                 start)) {
              request->CompleteWrite(kSource, NowUs());
            } else {
              request->Deny();
            }
          });
        })
        ->ReadNext();
  }

  const Link link_;
  const EngineViewId view_;
  const AlloyDialogs dialogs_;

  IMPLEMENT_REFCOUNTING(IntegrationBridge);
};

}  // namespace

bool StartPageRequests(AlloyGuestView& view,
                       EngineViewId id,
                       std::shared_ptr<TaskQueue> core,
                       std::weak_ptr<PageRequests> requests,
                       AlloyDialogs dialogs) {
  const CefRefPtr<AlloyGuestIntegration> integration = view.GetIntegration();
  return integration && integration->Start(new IntegrationBridge(
                            Link(std::move(core), std::move(requests)), id,
                            std::move(dialogs)));
}

PageDialog ReadDialog(AlloyGuestDialogRequest& request) {
  PageDialog dialog;
  dialog.id = request.GetId();
  dialog.kind = request.IsLeavingPage()                    ? DialogKind::kLeave
                : request.GetType() == JSDIALOGTYPE_PROMPT ? DialogKind::kPrompt
                : request.GetType() == JSDIALOGTYPE_CONFIRM
                    ? DialogKind::kConfirm
                    : DialogKind::kAlert;
  dialog.text = request.GetText().ToString();
  dialog.origin = request.GetRequestingOrigin().ToString();
  dialog.suggestion = request.GetDefaultAnswer().ToString();
  return dialog;
}

bool AnswerAlloyDialog(AlloyGuestDialogRequest& request,
                       bool accept,
                       const std::string& text) {
  return accept ? request.Accept(text, kSource, NowUs())
                : request.Dismiss(kSource, NowUs());
}

std::optional<PickerKind> PickerKindFor(const std::string& mode) {
  if (mode == "upload" || mode == "open") {
    return PickerKind::kFile;
  }
  if (mode == "upload-multiple" || mode == "open-multiple") {
    return PickerKind::kFiles;
  }
  if (mode == "upload-directory" || mode == "directory") {
    return PickerKind::kFolder;
  }
  return std::nullopt;
}

std::string TypeForName(const std::string& name) {
  const size_t dot = name.rfind('.');
  const std::string type =
      dot == std::string::npos
          ? ""
          : CefGetMimeType(name.substr(dot + 1)).ToString();
  return type.empty() ? "application/octet-stream" : type;
}

uint64_t AddSizes(uint64_t a, uint64_t b) {
  const uint64_t sum = a + b;
  return sum < a ? ~uint64_t{0} : sum;
}

std::string ClipboardSequence(uint64_t version) {
  const std::string digits = std::to_string(version);
  return std::string(32 - digits.size(), '0') + digits;
}

}  // namespace t1000
