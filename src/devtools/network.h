// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_DEVTOOLS_NETWORK_H_
#define T1000_DEVTOOLS_NETWORK_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "commands/json.h"
#include "devtools/tools_event.h"

namespace t1000 {

using Headers = std::map<std::string, std::string>;

struct NetworkRequest {
  // "r12", or "p3" for one that agents may not know of.
  std::string handle;
  uint64_t number = 0;  // Grows with each one that the asker may know of.
  std::string method;
  std::string url;
  std::string kind;  // One of RequestKinds().
  bool is_pending = true;
  int status = 0;     // HTTP. 0 if there is none.
  std::string error;  // Chromium's name for what went wrong, or "".
  std::string type;   // Of the content, like "text/html".
  bool from_cache = false;
  bool is_redirect = false;            // Another one goes on in its place.
  std::optional<double> milliseconds;  // Until it was complete.
  uint64_t bytes = 0;                  // As they came over the network.
  Headers sent;
  Headers received;
  std::string tools_id;  // For the developer tools.
};

// With an error, or a status from 400 on.
bool HasFailed(const NetworkRequest& request);

// The parameters of "Network.enable": how much the browser keeps for later. One
// message may have 64 MiB, and a text can get longer in JSON.
Json NetworkBuffers();

// The names for NetworkRequest::kind.
const std::vector<std::string>& RequestKinds();

struct NetworkQuery {
  bool only_failed = false;  // An error, or a status from 400 on.
  std::string kind;          // Empty: all.
  std::string text;          // A part of the URL.
  // Only what came after this number, also of the pages before. 0: everything
  // of the page that is there now.
  uint64_t after = 0;
  size_t most = 100;  // The newest ones.
  bool has_private = false;
};

struct NetworkAnswer {
  std::vector<NetworkRequest> requests;  // The oldest first.
  size_t left_out = 0;                   // Older ones.
  uint64_t last = 0;                     // See NetworkQuery::after.
  uint64_t lost = 0;
  // Whether it has listened since before this page began to load.
  bool is_complete = false;
};

// What the pages of one tab have loaded, as the developer tools tell it from
// the moment on in which they were turned on.
class NetworkLog {
 public:
  static constexpr size_t kMostRequests = 1000;

  struct Surroundings {
    // Whether there was a blindfold between these, or a part of one, in
    // milliseconds since 1970. 0 for the first: at any time at all.
    std::function<bool(double from_ms, double to_ms)> had_blindfold;
    std::function<double()> now_ms;
    // Whether a person has logged in by HTTP. Then the header has what they
    // typed.
    std::function<bool()> has_login_of_person = [] { return false; };
  };
  explicit NetworkLog(Surroundings surroundings);

  void Hear(const ToolsEvent& event);
  void Lose(uint64_t count) { lost_ += count; }

  NetworkAnswer List(const NetworkQuery& query) const;
  // |observer| is told of each request that is not private, as agents may see
  // it: when it begins, when its answer begins, and when it is complete.
  // |began_ms| is since 1970. If a blindfold comes in between, nothing follows.
  using Observer = std::function<void(const NetworkRequest&, double began_ms)>;
  void Observe(Observer observer) { observer_ = std::move(observer); }

  // Nothing if there is none, or it is private and |has_private| is false.
  std::optional<NetworkRequest> Find(const std::string& handle,
                                     bool has_private) const;

 private:
  struct Entry {
    NetworkRequest request;
    uint64_t order = 0;         // Among all of them.
    uint64_t public_order = 0;  // 0 if it began under a blindfold.
    bool is_private = false;    // It was so when the tools told of it.
    double began_ms = 0;        // Since 1970.
    double ended_ms = 0;
    double began = 0;  // Seconds, on the clock of the tools.
    // As the request and the answer had them themselves. See Chain.
    Headers sent;
    Headers received;
    int status = 0;
  };

  // All with one ID of the tools: a request and where it was redirected to. The
  // headers that were really sent and received come on a way of their own, in
  // the order of the redirects. Some redirects have none.
  struct Chain {
    struct Extra {
      Headers headers;
      int status = 0;
    };
    struct Hop {
      uint64_t order = 0;
      bool has_no_extra = false;  // As far as is known.
    };
    std::vector<Hop> hops;
    std::vector<Extra> sent;  // As they came.
    std::vector<Extra> received;
  };

  Entry* Latest(const Json& parameters);
  Entry* FindEntry(uint64_t order);
  void HearExtra(const ToolsEvent& event, bool is_sent);
  // Gives the headers in |chain| to its requests.
  void Spread(const Chain& chain);
  void DropOldest();
  bool IsPrivate(const ToolsEvent& event) const;
  bool IsPrivate(const Entry& entry) const;
  // As somebody may see it.
  NetworkRequest Show(const Entry& entry, bool has_private) const;

  void TellObserver(const Entry& entry) const;

  void Begin(const ToolsEvent& event);
  static void TakeStart(Entry& entry, const ToolsEvent& event);
  void HearResponse(Entry& entry, const Json& response);
  static void Complete(Entry& entry, const ToolsEvent& event);
  void PageLoaded(const Json& parameters);

  const Surroundings surroundings_;
  Observer observer_;
  std::map<uint64_t, Entry> entries_;  // By order.
  // By the ID of the tools. One without hops waits for its request.
  std::map<std::string, Chain> chains_;
  uint64_t last_ = 0;
  uint64_t last_public_ = 0;
  uint64_t last_private_ = 0;
  uint64_t page_start_ = 0;  // The order of the first request of the page.
  bool has_whole_page_ = false;
  uint64_t lost_ = 0;
};

}  // namespace t1000

#endif  // T1000_DEVTOOLS_NETWORK_H_
