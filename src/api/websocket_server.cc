// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api/websocket_server.h"

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <cerrno>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include "api/adopt.h"
#include "api/protocol.h"
#include "api/viewer_files.h"

namespace t1000 {
namespace {

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using boost::asio::ip::tcp;
using boost::system::error_code;

constexpr std::string_view kPath = "/api";

using Request = http::request<http::empty_body>;
using Response = http::response<http::string_body>;

std::string_view Header(const Request& request, http::field name) {
  const auto value = request[name];
  return {value.data(), value.size()};
}

Response Refusal(http::status status, const std::string& text) {
  Response response(status, 11);
  response.set(http::field::content_type, "text/plain");
  response.body() = text + "\n";
  response.keep_alive(false);
  response.prepare_payload();
  return response;
}

std::string_view PathOf(const Request& request) {
  const std::string_view target(request.target().data(),
                                request.target().size());
  return target.substr(0, target.find('?'));
}

Response Serve(const ViewerFile& file, http::verb method) {
  if (method != http::verb::get && method != http::verb::head) {
    Response response = Refusal(http::status::method_not_allowed,
                                "This is a file. It can only be fetched.");
    response.set(http::field::allow, "GET, HEAD");
    return response;
  }
  Response response(http::status::ok, 11);
  const std::string_view type = ContentTypeOf(file.name);
  response.set(http::field::content_type, {type.data(), type.size()});
  response.set("Content-Security-Policy",
               {kViewerPolicy.data(), kViewerPolicy.size()});
  response.set("X-Content-Type-Options", "nosniff");
  response.set("Referrer-Policy", "no-referrer");
  // Another T1000 may have others at the same address.
  response.set(http::field::cache_control, "no-cache");
  response.keep_alive(false);
  response.content_length(file.content.size());
  if (method == http::verb::get) {
    response.body() = file.content;
  }
  return response;
}

// What to answer a client that gets no WebSocket, or nothing if it gets one.
std::optional<Response> AnswerWithoutWebSocket(const Request& request,
                                               const WebAccess& access) {
  const std::string_view host = Header(request, http::field::host);
  if (!access.AllowsHost(host)) {
    return Refusal(http::status::forbidden,
                   "T1000 does not know this name of its machine. Add it to "
                   "api.websocket.hosts in the configuration.");
  }
  if (request.count(http::field::origin) != 0 &&
      !access.AllowsOrigin(Header(request, http::field::origin), host)) {
    return Refusal(http::status::forbidden,
                   "This web page may not use T1000. Add its origin to "
                   "api.websocket.origins in the configuration.");
  }
  // Before the token: the viewer holds nothing, and a browser cannot show it
  // here.
  if (const ViewerFile* const file = FindViewerFile(PathOf(request))) {
    return Serve(*file, request.method());
  }
  if (request.count(http::field::authorization) != 0 &&
      !access.HasToken(Header(request, http::field::authorization))) {
    Response response =
        Refusal(http::status::unauthorized,
                "This is not the token of T1000. Programs of the same user "
                "find it in $XDG_RUNTIME_DIR/t1000/api.json.");
    response.set(http::field::www_authenticate, "Bearer");
    return response;
  }
  if (PathOf(request) != kPath) {
    return Refusal(http::status::not_found, "There is nothing here.");
  }
  if (!websocket::is_upgrade(request)) {
    Response response = Refusal(http::status::upgrade_required,
                                "This is the address of a WebSocket.");
    response.set(http::field::upgrade, "websocket");
    return response;
  }
  return std::nullopt;
}

// Kept alive by its pending operations, and by who holds its connection.
class WebClient final : public ApiCarrier,
                        public std::enable_shared_from_this<WebClient> {
 public:
  WebClient(boost::asio::io_context& io,
            tcp::socket client,
            std::shared_ptr<const WebAccess> access,
            const WebLimits& limits,
            ApiHost& host)
      : socket_(std::move(client)),
        hello_timer_(io),
        idle_limit_(limits.idle),
        access_(std::move(access)),
        connection_(
            std::make_shared<ApiConnection>(host, *this, access_->token())) {
    hello_timer_.expires_after(limits.hello);
  }

  ApiConnection& connection() const { return *connection_; }

  void Start() {
    hello_timer_.async_wait([weak = weak_from_this()](const error_code& error) {
      const auto self = weak.lock();
      if (self && !error) {
        self->OnHelloLimit();
      }
    });
    http::async_read_header(
        socket_.next_layer(), input_, parser_,
        [self = shared_from_this()](const error_code& error, size_t) {
          if (error) {
            self->Close();
          } else {
            self->OnRequest();
          }
        });
  }

  void Send(ApiMessage message) override {
    socket_.binary(message->binary);
    socket_.async_write(
        boost::asio::buffer(message->data),
        [self = shared_from_this(), message](const error_code& error, size_t) {
          if (error) {
            self->Close();
          } else {
            self->connection_->OnSent();
          }
        });
  }

  void Finish() override {
    if (!is_open_) {
      return Cut();
    }
    // Who is refused has not said hello. Everybody else only leaves this way
    // when T1000 stops.
    socket_.async_close(
        connection_->HasSaidHello() ? websocket::close_code::going_away
                                    : websocket::close_code::policy_error,
        [self = shared_from_this()](const error_code&) { self->Close(); });
  }

  void Cut() override {
    boost::asio::post(socket_.get_executor(),
                      [self = shared_from_this()] { self->Close(); });
  }

 private:
  void OnRequest() {
    // Nothing may follow the request before it is answered.
    input_.clear();
    const Request& request = parser_.get();
    if (auto answer = AnswerWithoutWebSocket(request, *access_)) {
      return AnswerAndClose(*std::move(answer));
    }
    if (request.count(http::field::authorization) != 0) {
      connection_->OnTokenShown();
    }
    // Sends pings to a silent client, and gives up if nothing comes back.
    auto timeouts =
        websocket::stream_base::timeout::suggested(beast::role_type::server);
    timeouts.idle_timeout = idle_limit_;
    socket_.set_option(timeouts);
    // One frame for each message.
    socket_.auto_fragment(false);
    socket_.async_accept(request,
                         [self = shared_from_this()](const error_code& error) {
                           if (error) {
                             return self->Close();
                           }
                           self->is_open_ = true;
                           self->ReadNext();
                         });
  }

  void AnswerAndClose(Response response) {
    const auto shared = std::make_shared<Response>(std::move(response));
    http::async_write(
        socket_.next_layer(), *shared,
        [self = shared_from_this(), shared](const error_code&, size_t) {
          error_code ignored;
          self->socket_.next_layer().shutdown(tcp::socket::shutdown_send,
                                              ignored);
          self->Close();
        });
  }

  void ReadNext() {
    if (!connection_->Reads()) {
      return;
    }
    socket_.read_message_max(connection_->MaxMessage());
    socket_.async_read(
        input_, [self = shared_from_this()](const error_code& error, size_t) {
          self->OnRead(error);
        });
  }

  void OnRead(const error_code& error) {
    if (error) {
      return Close();
    }
    if (socket_.got_text()) {
      const auto data = input_.cdata();
      connection_->OnMessage(
          {static_cast<const char*>(data.data()), data.size()});
    } else {
      connection_->OnBadMessage("Messages must be text frames.");
    }
    input_.clear();
    ReadNext();
  }

  void OnHelloLimit() {
    if (!connection_->HasSaidHello()) {
      Close();
    }
  }

  void Close() {
    error_code ignored;
    socket_.next_layer().close(ignored);
    connection_->OnClosed();
  }

  websocket::stream<tcp::socket> socket_;
  boost::asio::steady_timer hello_timer_;
  const std::chrono::steady_clock::duration idle_limit_;
  const std::shared_ptr<const WebAccess> access_;

  beast::flat_buffer input_;
  http::request_parser<http::empty_body> parser_;
  const std::shared_ptr<ApiConnection> connection_;
  bool is_open_ = false;  // There is a WebSocket.
};

struct FreeAddresses {
  void operator()(addrinfo* addresses) const { freeaddrinfo(addresses); }
};

UniqueFd ListenAt(const addrinfo& address) {
  UniqueFd listening(socket(address.ai_family,
                            address.ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK,
                            address.ai_protocol));
  const int on = 1;
  if (!listening ||
      setsockopt(listening.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) !=
          0 ||
      // Clients inherit this. Without it, a short answer can wait for a while.
      setsockopt(listening.get(), IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on)) !=
          0 ||
      bind(listening.get(), address.ai_addr, address.ai_addrlen) != 0 ||
      listen(listening.get(), SOMAXCONN) != 0) {
    return UniqueFd();
  }
  return listening;
}

// Where the socket is reached on this machine. A program cannot connect to "all
// addresses".
std::string UrlOf(int listening) {
  sockaddr_storage storage = {};
  auto* const address = reinterpret_cast<sockaddr*>(&storage);
  socklen_t size = sizeof(storage);
  getsockname(listening, address, &size);
  if (storage.ss_family == AF_INET6) {
    auto* const six = reinterpret_cast<sockaddr_in6*>(&storage);
    if (IN6_IS_ADDR_UNSPECIFIED(&six->sin6_addr)) {
      six->sin6_addr = in6addr_loopback;
    }
  } else {
    auto* const four = reinterpret_cast<sockaddr_in*>(&storage);
    if (four->sin_addr.s_addr == htonl(INADDR_ANY)) {
      four->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
  }
  char host[NI_MAXHOST] = "";
  char port[NI_MAXSERV] = "";
  getnameinfo(address, size, host, sizeof(host), port, sizeof(port),
              NI_NUMERICHOST | NI_NUMERICSERV);
  const std::string name = storage.ss_family == AF_INET6
                               ? "[" + std::string(host) + "]"
                               : std::string(host);
  return "ws://" + name + ":" + port + std::string(kPath);
}

}  // namespace

TcpListener ListenOnTcp(const std::string& name, uint16_t port) {
  TcpListener listener;
  addrinfo wanted = {};
  wanted.ai_family = AF_UNSPEC;
  wanted.ai_socktype = SOCK_STREAM;
  wanted.ai_flags = AI_PASSIVE | AI_NUMERICSERV;
  addrinfo* found = nullptr;
  const int problem =
      getaddrinfo(name.c_str(), std::to_string(port).c_str(), &wanted, &found);
  const std::unique_ptr<addrinfo, FreeAddresses> addresses(found);
  std::string reason = problem ? gai_strerror(problem) : "";
  for (const addrinfo* address = found; address && !listener.socket;
       address = address->ai_next) {
    listener.socket = ListenAt(*address);
    reason = std::strerror(errno);
  }
  if (listener.socket) {
    listener.url = UrlOf(listener.socket.get());
  } else {
    listener.error = "cannot listen on " + name + ", port " +
                     std::to_string(port) + ": " + reason +
                     ". Change api.websocket.listen or api.websocket.port in "
                     "the configuration";
  }
  return listener;
}

std::shared_ptr<ApiConnection> ServeWebClient(
    boost::asio::io_context& io,
    UniqueFd client,
    std::shared_ptr<const WebAccess> access,
    const WebLimits& limits,
    ApiHost& host) {
  sockaddr_storage peer = {};
  socklen_t size = sizeof(peer);
  const bool is_v6 =
      getpeername(client.get(), reinterpret_cast<sockaddr*>(&peer), &size) ==
          0 &&
      peer.ss_family == AF_INET6;
  tcp::socket socket =
      Adopt<tcp::socket>(io, is_v6 ? tcp::v6() : tcp::v4(), std::move(client));
  const auto carrier = std::make_shared<WebClient>(
      io, std::move(socket), std::move(access), limits, host);
  carrier->Start();
  return HoldWithCarrier(carrier);
}

}  // namespace t1000
