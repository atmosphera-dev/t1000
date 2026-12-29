// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/server.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>

#include "api/access.h"
#include "api/connection.h"
#include "api/listener.h"
#include "api/protocol.h"
#include "api/unix_server.h"
#include "api/websocket_server.h"

namespace t1000 {
namespace {

// The name of the API among the plugins, which cannot have it.
constexpr char kApi[] = "api";

// How long the last answers may take to leave. Every call has its answer by
// then, so only a client that does not read needs this.
constexpr std::chrono::seconds kLeaveLimit(2);

// How many clients of the WebSocket may be there at a time without having said
// hello. They may be anybody, and each takes a file descriptor.
constexpr size_t kMaxStrangers = 64;

// Outlives the server, because the core may still have something for it.
struct Loop {
  boost::asio::io_context io{1};
  // Without any, no event needs to come here.
  std::atomic<bool> has_subscribers = false;
};

// Runs |task| on the thread of the API, unless that has ended.
template <typename Task>
void PostTo(const std::weak_ptr<Loop>& weak, Task task) {
  if (const auto loop = weak.lock()) {
    boost::asio::post(loop->io, std::move(task));
  }
}

}  // namespace

class ApiServer::State final : private ApiHost {
 public:
  State(std::shared_ptr<TaskQueue> core,
        std::shared_ptr<CommandRegistry> registry,
        std::shared_ptr<EventBus> events,
        std::shared_ptr<LiveTabs> live,
        std::function<void(const Caller&)> caller_gone,
        std::function<void(const std::string&)> log)
      : core_(std::move(core)),
        registry_(std::move(registry)),
        events_(std::move(events)),
        live_(std::move(live)),
        caller_gone_(std::move(caller_gone)),
        log_(std::move(log)) {}

  std::optional<std::string> Start(const ApiOptions& options,
                                   const ApiEnvironment& environment) {
    if (!options.socket && !options.websocket) {
      return std::nullopt;
    }
    std::string problem;
    place_ = ApiPlace::Claim(environment.runtime_directory, problem);
    if (place_ && options.socket) {
      problem = OpenSocket(environment.user);
    }
    if (place_ && problem.empty() && options.websocket) {
      problem = OpenWebSocket(*options.websocket, {environment.hello_limit,
                                                   environment.idle_limit});
    }
    if (!problem.empty()) {
      listeners_.clear();
      place_.reset();
      return problem;
    }
    Run();
    return std::nullopt;
  }

  bool running() const { return thread_.joinable(); }

  // Ends the thread once everything is sent. From any thread.
  void BeginStop() {
    PostTo(loop_, [this] {
      for (const auto& listener : listeners_) {
        listener->Close();
      }
      for (const auto& connection : connections_) {
        connection->StopReading();
      }
      // Through the core, behind the last calls, so that their answers are here
      // before the end.
      core_->Post([this] {
        if (live_) {
          live_->StopWaiting();
        }
        // Answering a command takes another step there.
        core_->Post([this] { PostTo(loop_, [this] { FinishAll(); }); });
      });
    });
  }

  void Join() {
    thread_.join();
    place_.reset();  // Only now may another T1000 have it.
  }

 private:
  // These return what is wrong, or "".

  std::string OpenSocket(uid_t user) {
    std::string problem;
    UniqueFd socket = ListenOnUnixSocket(place_->socket(), problem);
    if (socket) {
      Listen(std::move(socket), [this, user](UniqueFd client) {
        connections_.push_back(
            ServeUnixClient(loop_->io, std::move(client), user, *this));
      });
      Log("programs of this user can connect to " + place_->socket().string());
    }
    return problem;
  }

  std::string OpenWebSocket(const WebSocketOptions& options,
                            const WebLimits& limits) {
    std::string problem;
    std::string token = options.token_file
                            ? ReadApiToken(*options.token_file, problem)
                            : NewApiToken();
    if (!problem.empty()) {
      return problem;
    }
    TcpListener tcp = ListenOnTcp(options.listen, options.port);
    if (!tcp.socket) {
      return tcp.error;
    }
    if (const auto unwritten = place_->Publish(tcp.url, token)) {
      return *unwritten;
    }
    const auto access =
        std::make_shared<const WebAccess>(options, std::move(token));
    Listen(std::move(tcp.socket), [this, access, limits](UniqueFd client) {
      connections_.push_back(
          ServeWebClient(loop_->io, std::move(client), access, limits, *this));
      strangers_.push_back(connections_.back());
      while (CountStrangers() > kMaxStrangers) {
        CutOldestStranger();
      }
    });
    Log("programs can connect to " + tcp.url + ", with the token in " +
        place_->access_file().string());
    return "";
  }

  // |serve| may throw. That ends the one client, never the thread.
  void Listen(UniqueFd socket, Listener::OnClient serve) {
    const auto on_client = [this, serve = std::move(serve)](UniqueFd client) {
      try {
        serve(std::move(client));
      } catch (const std::exception& problem) {
        Log("could not serve a client: " + std::string(problem.what()));
      }
    };
    listeners_.push_back(
        std::make_unique<Listener>(loop_->io, std::move(socket), on_client,
                                   [this] { return CutOldestStranger(); }));
  }

  size_t CountStrangers() {
    std::erase_if(strangers_, [](const auto& connection) {
      return connection->HasSaidHello();
    });
    return strangers_.size();
  }

  // False if there is none.
  bool CutOldestStranger() {
    if (CountStrangers() == 0) {
      return false;
    }
    strangers_.front()->Cut();
    strangers_.erase(strangers_.begin());
    return true;
  }

  void Run() {
    events_->AddObserverForPeopleToo(
        [weak = std::weak_ptr(loop_), this](const Event& event) {
          const auto loop = weak.lock();
          if (loop && loop->has_subscribers) {
            // Once the thread has ended this never runs, so |this| is there.
            PostTo(loop, [this, event] { Deliver(event); });
          }
        });
    thread_ = std::thread([this] {
      const auto work = boost::asio::make_work_guard(loop_->io);
      loop_->io.run();
    });
  }

  void Deliver(const Event& event) {
    ApiMessage message;
    const auto connections = connections_;
    for (const auto& connection : connections) {
      if (connection->Wants(event)) {
        if (!message) {
          message = TextMessage(ApiEvent(event));
        }
        connection->SendEvent(message);
      }
    }
  }

  void FinishAll() {
    stopping_ = true;
    const auto connections = connections_;
    for (const auto& connection : connections) {
      connection->Finish();
    }
    leave_timer_.expires_after(kLeaveLimit);
    leave_timer_.async_wait([this](const boost::system::error_code& error) {
      if (!error) {
        CutAll();
      }
    });
    EndIfDone();
  }

  void CutAll() {
    const auto connections = connections_;
    for (const auto& connection : connections) {
      connection->Cut();
    }
  }

  void EndIfDone() {
    if (stopping_ && connections_.empty()) {
      loop_->io.stop();
    }
  }

  // ApiHost:

  uint64_t NextNumber() override { return ++last_number_; }

  std::string Version() const override { return T1000_VERSION; }

  // |done|, to be called on any thread. Empty if that is.
  CommandDone Bring(CommandDone done) const {
    if (!done) {
      return nullptr;
    }
    return [weak = std::weak_ptr(loop_),
            done = std::move(done)](const CommandResult& result) {
      PostTo(weak, [done, result] { done(result); });
    };
  }

  void Call(const Caller& caller,
            const std::string& command,
            Json parameters,
            CommandDone done) override {
    core_->Post([registry = registry_, live = live_, caller, command,
                 parameters = std::move(parameters),
                 answer = Bring(std::move(done))] {
      const auto call = [registry, caller, command, parameters, answer] {
        // At once, or live input that came later would overtake it.
        registry->CallNow(kApi, caller, command, parameters, answer);
      };
      if (live) {
        // Also without an answer it is not carried out if input got lost.
        live->CallInOrder(
            caller, command, parameters, call,
            answer ? answer : CommandDone([](const CommandResult&) {}));
      } else {
        call();
      }
    });
  }

  void CallLive(ApiConnection& connection,
                const std::string& method,
                Json parameters,
                CommandDone done) override {
    if (!live_) {
      return Call(connection.caller(), method, std::move(parameters),
                  std::move(done));
    }
    LiveClient client;
    client.caller = connection.caller();
    client.local = connection.CarriesFiles();
    client.send = [weak = std::weak_ptr(loop_),
                   target = connection.weak_from_this()](ApiMessage message) {
      PostTo(weak, [target, message = std::move(message)] {
        if (const auto receiver = target.lock()) {
          receiver->Send(message);
        }
      });
    };
    core_->Post([live = live_, client = std::move(client), method,
                 parameters = std::move(parameters),
                 answer = Bring(std::move(done))] {
      live->Handle(client, method, parameters, answer);
    });
  }

  void OnSubscribed() override {
    loop_->has_subscribers =
        std::any_of(connections_.begin(), connections_.end(),
                    [](const auto& other) { return other->HasSubscribed(); });
  }

  void OnGone(const ApiConnection& connection, const Caller* caller) override {
    for (auto* const list : {&connections_, &strangers_}) {
      std::erase_if(*list, [&connection](const auto& other) {
        return other.get() == &connection;
      });
    }
    OnSubscribed();
    if (caller) {
      core_->Post(
          [core = core_, live = live_, tell = caller_gone_, gone = *caller] {
            if (live) {
              live->Forget(gone);
            }
            // Behind what the last calls of the client have just put into the
            // queue.
            core->Post([tell, gone] { tell(gone); });
          });
    }
    EndIfDone();
  }

  void Log(const std::string& message) override {
    log_("[" + std::string(kApi) + "] " + message);
  }

  const std::shared_ptr<TaskQueue> core_;
  const std::shared_ptr<CommandRegistry> registry_;
  const std::shared_ptr<EventBus> events_;
  const std::shared_ptr<LiveTabs> live_;
  const std::function<void(const Caller&)> caller_gone_;
  const std::function<void(const std::string&)> log_;
  std::unique_ptr<ApiPlace> place_;
  const std::shared_ptr<Loop> loop_ = std::make_shared<Loop>();
  std::thread thread_;
  // Used on |thread_| only, once it runs:
  std::vector<std::unique_ptr<Listener>> listeners_;
  boost::asio::steady_timer leave_timer_{loop_->io};
  // Each until it is closed. They hold the carriers too.
  std::vector<std::shared_ptr<ApiConnection>> connections_;
  // Those on the WebSocket that have not said hello, the oldest first.
  std::vector<std::shared_ptr<ApiConnection>> strangers_;
  uint64_t last_number_ = 0;
  bool stopping_ = false;
};

ApiServer::ApiServer(std::shared_ptr<TaskQueue> core,
                     std::shared_ptr<CommandRegistry> registry,
                     std::shared_ptr<EventBus> events,
                     std::shared_ptr<LiveTabs> live,
                     std::function<void(const Caller&)> caller_gone,
                     std::function<void(const std::string&)> log)
    : state_(std::make_unique<State>(std::move(core),
                                     std::move(registry),
                                     std::move(events),
                                     std::move(live),
                                     std::move(caller_gone),
                                     std::move(log))) {}

ApiServer::~ApiServer() {
  Stop();
}

std::optional<std::string> ApiServer::Start(const ApiOptions& options,
                                            const ApiEnvironment& environment) {
  return state_->Start(options, environment);
}

void ApiServer::Stop() {
  if (state_->running()) {
    state_->BeginStop();
    state_->Join();
  }
}

}  // namespace t1000
