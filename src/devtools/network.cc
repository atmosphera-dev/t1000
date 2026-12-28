// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "devtools/network.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include "devtools/fields.h"

namespace t1000 {
namespace {

std::string LowerCase(std::string text) {
  for (char& character : text) {
    character =
        static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
  }
  return text;
}

Headers ReadHeaders(const Json& headers) {
  Headers read;
  for (const auto& [name, value] : headers.items()) {
    if (value.is_string()) {
      read[LowerCase(name)] = value;
    }
  }
  return read;
}

// The tools' "ResourceType" as one of RequestKinds().
std::string KindOf(const std::string& type) {
  const std::string name = LowerCase(type);
  if (name == "xhr" || name == "eventsource") {
    return "fetch";
  }
  const auto& kinds = RequestKinds();
  return std::find(kinds.begin(), kinds.end(), name) != kinds.end() ? name
                                                                    : "other";
}

// "a=...; b=..." for "a=1; b=2".
std::string WithoutValues(const std::string& cookies, char between) {
  std::string names;
  size_t start = 0;
  while (start < cookies.size()) {
    const size_t end = std::min(cookies.find(between, start), cookies.size());
    const std::string cookie = cookies.substr(start, end - start);
    names += cookie.substr(0, cookie.find('=')) + "=...";
    if (end < cookies.size()) {
      names += between;
    }
    start = end + 1;
  }
  return names;
}

// Without what somebody has got who logged in under a blindfold.
// The address of the page before may be such a thing, too.
Headers WithoutSecrets(Headers headers, bool is_page) {
  for (auto& [name, value] : headers) {
    if (name == "cookie") {
      value = WithoutValues(value, ';');
    } else if (name == "set-cookie") {
      value = WithoutValues(value, '\n');
    } else if (name == "authorization" || name == "proxy-authorization" ||
               (name == "referer" && is_page)) {
      value = "...";
    }
  }
  return headers;
}

}  // namespace

bool HasFailed(const NetworkRequest& request) {
  return !request.error.empty() || request.status >= 400;
}

Json NetworkBuffers() {
  return {{"maxTotalBufferSize", 50 << 20}, {"maxResourceBufferSize", 8 << 20}};
}

const std::vector<std::string>& RequestKinds() {
  static const std::vector<std::string> kKinds = {
      "document", "stylesheet", "image",     "media", "font",
      "script",   "fetch",      "websocket", "other"};
  return kKinds;
}

NetworkLog::NetworkLog(Surroundings surroundings)
    : surroundings_(std::move(surroundings)) {}

void NetworkLog::Hear(const ToolsEvent& event) {
  const std::string& method = event.method;
  const Json& parameters = event.parameters;
  if (method == "Page.frameNavigated") {
    return PageLoaded(parameters);
  }
  if (method == "Network.requestWillBeSent" ||
      method == "Network.webSocketCreated") {
    return Begin(event);
  }
  const bool is_sent = method == "Network.requestWillBeSentExtraInfo";
  if (is_sent || method == "Network.responseReceivedExtraInfo") {
    return HearExtra(event, is_sent);
  }
  Entry* const entry = Latest(parameters);
  if (!entry) {
    return;
  }
  entry->is_private = entry->is_private || IsPrivate(event);
  if (method == "Network.responseReceived" ||
      method == "Network.webSocketHandshakeResponseReceived") {
    HearResponse(*entry, ObjectOf(parameters, "response"));
    TellObserver(*entry);
  } else if (method == "Network.webSocketWillSendHandshakeRequest") {
    TakeStart(*entry, event);
    entry->sent =
        ReadHeaders(ObjectOf(ObjectOf(parameters, "request"), "headers"));
    Spread(chains_[entry->request.tools_id]);
  } else if (method == "Network.requestServedFromCache") {
    entry->request.from_cache = true;
  } else if (method == "Network.loadingFinished" ||
             method == "Network.loadingFailed" ||
             method == "Network.webSocketClosed" ||
             method == "Network.webSocketFrameError") {
    const bool was_pending = entry->request.is_pending;
    Complete(*entry, event);
    if (was_pending) {
      TellObserver(*entry);
    }
  }
}

NetworkAnswer NetworkLog::List(const NetworkQuery& query) const {
  NetworkAnswer answer;
  answer.last = query.has_private ? last_ : last_public_;
  answer.lost = lost_;
  answer.is_complete = has_whole_page_;
  for (const auto& [order, entry] : entries_) {
    if (!query.has_private && IsPrivate(entry)) {
      continue;
    }
    NetworkRequest request = Show(entry, query.has_private);
    const bool is_asked_for =
        query.after == 0 ? order >= page_start_ : request.number > query.after;
    if (is_asked_for && (!query.only_failed || HasFailed(request)) &&
        (query.kind.empty() || request.kind == query.kind) &&
        request.url.find(query.text) != std::string::npos) {
      answer.requests.push_back(std::move(request));
    }
  }
  if (answer.requests.size() > query.most) {
    answer.left_out = answer.requests.size() - query.most;
    answer.requests.erase(
        answer.requests.begin(),
        answer.requests.begin() + static_cast<long>(answer.left_out));
  }
  return answer;
}

std::optional<NetworkRequest> NetworkLog::Find(const std::string& handle,
                                               bool has_private) const {
  for (const auto& [order, entry] : entries_) {
    if (entry.request.handle == handle) {
      return has_private || !IsPrivate(entry)
                 ? std::optional(Show(entry, has_private))
                 : std::nullopt;
    }
  }
  return std::nullopt;
}

NetworkLog::Entry* NetworkLog::Latest(const Json& parameters) {
  const auto chain = chains_.find(TextOf(parameters, "requestId"));
  return chain == chains_.end() || chain->second.hops.empty()
             ? nullptr
             : FindEntry(chain->second.hops.back().order);
}

NetworkLog::Entry* NetworkLog::FindEntry(uint64_t order) {
  const auto entry = entries_.find(order);
  return entry == entries_.end() ? nullptr : &entry->second;
}

void NetworkLog::HearExtra(const ToolsEvent& event, bool is_sent) {
  const Json& parameters = event.parameters;
  const std::string id = TextOf(parameters, "requestId");
  // Some never get a request.
  if (!chains_.contains(id) && chains_.size() >= 2 * kMostRequests) {
    return;
  }
  Chain& chain = chains_[id];
  Chain::Extra extra{ReadHeaders(ObjectOf(parameters, "headers")),
                     IntOf(parameters, "statusCode")};
  (is_sent ? chain.sent : chain.received).push_back(std::move(extra));
  if (Entry* const latest = Latest(parameters)) {
    latest->is_private = latest->is_private || IsPrivate(event);
  }
  Spread(chain);
}

void NetworkLog::Spread(const Chain& chain) {
  size_t next = 0;  // Of the extra headers.
  for (const Chain::Hop& hop : chain.hops) {
    const size_t place = hop.has_no_extra ? std::string::npos : next++;
    Entry* const entry = FindEntry(hop.order);
    if (!entry) {
      continue;
    }
    NetworkRequest& request = entry->request;
    request.sent =
        place < chain.sent.size() ? chain.sent[place].headers : entry->sent;
    const bool has_received = place < chain.received.size();
    request.received =
        has_received ? chain.received[place].headers : entry->received;
    request.status = entry->status == 0 && has_received
                         ? chain.received[place].status
                         : entry->status;
  }
}

bool NetworkLog::IsPrivate(const ToolsEvent& event) const {
  return event.is_private ||
         surroundings_.had_blindfold(event.told_ms, event.told_ms);
}

// Also one that began before a blindfold and has not ended before it.
bool NetworkLog::IsPrivate(const Entry& entry) const {
  return entry.is_private ||
         surroundings_.had_blindfold(
             entry.began_ms, entry.request.is_pending ? surroundings_.now_ms()
                                                      : entry.ended_ms);
}

NetworkRequest NetworkLog::Show(const Entry& entry, bool has_private) const {
  NetworkRequest request = entry.request;
  request.number = has_private ? entry.order : entry.public_order;
  const bool had_blindfold = surroundings_.had_blindfold(0, 0);
  if (!has_private && (had_blindfold || surroundings_.has_login_of_person())) {
    const bool is_page = had_blindfold && request.kind == "document";
    request.sent = WithoutSecrets(std::move(request.sent), is_page);
    request.received = WithoutSecrets(std::move(request.received), is_page);
  }
  return request;
}

void NetworkLog::TellObserver(const Entry& entry) const {
  if (observer_ && !IsPrivate(entry)) {
    observer_(Show(entry, false), entry.began_ms);
  }
}

void NetworkLog::Begin(const ToolsEvent& event) {
  const Json& parameters = event.parameters;
  const std::string id = TextOf(parameters, "requestId");
  // Each redirect goes on with the same ID.
  if (Entry* const before = Latest(parameters);
      before && parameters.contains("redirectResponse")) {
    HearResponse(*before, ObjectOf(parameters, "redirectResponse"));
    Complete(*before, event);
    before->request.is_redirect = true;
    TellObserver(*before);
    chains_[id].hops.back().has_no_extra =
        parameters.contains("redirectHasExtraInfo") &&
        !FlagOf(parameters, "redirectHasExtraInfo");
  }
  const Json& sent = ObjectOf(parameters, "request");
  Entry entry;
  NetworkRequest& request = entry.request;
  request.tools_id = id;
  // That of a WebSocket has no "request".
  request.url = sent.empty() ? TextOf(parameters, "url") : TextOf(sent, "url");
  if (request.url.starts_with("data:")) {
    return;  // Nothing is loaded.
  }
  request.method = sent.empty() ? "GET" : TextOf(sent, "method");
  request.kind =
      sent.empty() ? "websocket" : KindOf(TextOf(parameters, "type"));
  entry.sent = ReadHeaders(ObjectOf(sent, "headers"));
  TakeStart(entry, event);
  entry.is_private = IsPrivate(event) || surroundings_.had_blindfold(
                                             entry.began_ms, entry.began_ms);
  entry.order = ++last_;
  if (entry.is_private) {
    request.handle = "p" + std::to_string(++last_private_);
  } else {
    entry.public_order = ++last_public_;
    request.handle = "r" + std::to_string(entry.public_order);
  }
  Chain& chain = chains_[id];
  chain.hops.push_back({entry.order});
  Entry& kept = entries_[entry.order];
  kept = std::move(entry);
  Spread(chain);
  TellObserver(kept);
  if (entries_.size() > kMostRequests) {
    DropOldest();
  }
}

void NetworkLog::TakeStart(Entry& entry, const ToolsEvent& event) {
  const Json& parameters = event.parameters;
  entry.began = NumberOf(parameters, "timestamp");
  entry.began_ms = NumberOf(parameters, "wallTime") * 1000;
  if (entry.began_ms <= 0) {
    entry.began_ms = event.told_ms;
  }
}

void NetworkLog::DropOldest() {
  const auto oldest = entries_.begin();
  const auto chain = chains_.find(oldest->second.request.tools_id);
  if (chain != chains_.end() && !chain->second.hops.empty() &&
      chain->second.hops.back().order == oldest->first) {
    chains_.erase(chain);
  }
  lost_ += oldest->second.is_private ? 0 : 1;
  entries_.erase(oldest);
}

void NetworkLog::HearResponse(Entry& entry, const Json& response) {
  NetworkRequest& request = entry.request;
  entry.status = IntOf(response, "status");
  request.type = TextOf(response, "mimeType");
  request.from_cache = request.from_cache || FlagOf(response, "fromDiskCache");
  entry.received = ReadHeaders(ObjectOf(response, "headers"));
  Spread(chains_[request.tools_id]);
}

void NetworkLog::Complete(Entry& entry, const ToolsEvent& event) {
  const Json& parameters = event.parameters;
  NetworkRequest& request = entry.request;
  if (!request.is_pending) {
    return;
  }
  request.is_pending = false;
  entry.ended_ms = event.told_ms;
  const double ended = NumberOf(parameters, "timestamp");
  if (ended > 0 && entry.began > 0) {
    request.milliseconds = std::max(0.0, (ended - entry.began) * 1000);
  }
  request.bytes = CountOf(parameters, "encodedDataLength");
  const std::string blocked = TextOf(parameters, "blockedReason");
  request.error = !blocked.empty() ? "blocked: " + blocked
                  : FlagOf(parameters, "canceled")
                      ? "canceled"
                      : TextOf(parameters, "errorText") +
                            TextOf(parameters, "errorMessage");
}

// The request for a document has the ID of its loader.
void NetworkLog::PageLoaded(const Json& parameters) {
  const Json& frame = ObjectOf(parameters, "frame");
  if (frame.contains("parentId")) {
    return;
  }
  const auto document = chains_.find(TextOf(frame, "loaderId"));
  has_whole_page_ = false;
  page_start_ = last_ + 1;
  lost_ = 0;
  if (document == chains_.end()) {
    return;
  }
  // The first of its redirects belongs to it as well.
  for (const Chain::Hop& hop : document->second.hops) {
    if (entries_.contains(hop.order)) {
      has_whole_page_ = true;
      page_start_ = hop.order;
      return;
    }
  }
}

}  // namespace t1000
