// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace t1000 {
namespace {

// Only a stuck test waits this long.
constexpr std::chrono::seconds kPatience{60};

// A browser may wait for some bytes before it shows any of them.
constexpr size_t kHalfPage = 200'000;

void Require(bool worked, const char* what) {
  if (!worked) {
    std::perror(what);
    std::abort();
  }
}

// The value of a header, or "".
std::string HeaderOf(const std::string& request, const std::string& name) {
  const std::string start = "\r\n" + name + ": ";
  const size_t found = request.find(start);
  if (found == std::string::npos) {
    return "";
  }
  const size_t value = found + start.size();
  return request.substr(value, request.find("\r\n", value) - value);
}

std::string BodyOf(const std::string& request) {
  return request.substr(request.find("\r\n\r\n") + 4);
}

// How long the request is, or 0 while its head is not complete.
size_t SizeOf(const std::string& request) {
  const size_t head = request.find("\r\n\r\n");
  if (head == std::string::npos) {
    return 0;
  }
  const std::string body = HeaderOf(request, "Content-Length");
  return head + 4 + (body.empty() ? 0 : std::stoul(body));
}

std::string ReadRequest(int connection) {
  std::string request;
  std::vector<char> buffer(1 << 16);
  while (SizeOf(request) == 0 || request.size() < SizeOf(request)) {
    const ssize_t size = recv(connection, buffer.data(), buffer.size(), 0);
    if (size <= 0) {
      return "";
    }
    request.append(buffer.data(), static_cast<size_t>(size));
  }
  return request;
}

std::string PathOf(const std::string& request) {
  const size_t start = request.find(' ') + 1;
  return request.substr(start, request.find(' ', start) - start);
}

std::string CookiesOf(const std::string& request) {
  const std::string cookies = HeaderOf(request, "Cookie");
  return cookies.empty() ? "none" : cookies;
}

std::string Page(const std::string& title, const std::string& script = "") {
  return "<!doctype html><title>" + title + "</title><script>" + script +
         "</script><p>Hello";
}

// The color comes first: a page may be drawn before all of it has arrived.
std::string ColorPage(const std::string& color) {
  return "<!doctype html><title>" + color +
         "</title><style>body{background:" + color + "}</style>";
}

// Its title says what it sees of its viewport.
// The list opens below or above the select box, in one color except for the
// option under the mouse.
std::string SelectPage() {
  std::string options;
  for (int i = 0; i < 6; ++i) {
    options += "<option>&nbsp;";
  }
  return "<!doctype html><title>select</title><style>body{background:"
         "rgb(200,30,60)}select{position:fixed;inset:45vh 25vw;width:50vw}"
         "option{background:rgb(20,160,70)}</style><select>" +
         options + "</select>";
}

std::string OpenerPage() {
  return Page("opener",
              "let child;onclick=()=>{child=open('/child')};setInterval(()=>{"
              "if(child&&child.closed)document.title='child closed'},20)");
}

std::string ChildPage() {
  return Page(
             "child",
             "document.title='child of '+(opener?opener.document.title:'none');"
             "if(opener)opener.document.title='has child'") +
         "<style>body{background:blue}</style>";
}

std::string QuartersPage() {
  return "<!doctype html><title>quarters</title><style>"
         "body{margin:0;display:grid;grid:50vh 50vh/50vw 50vw}</style>"
         "<script>(onresize=()=>{document.title=`${innerWidth}x${innerHeight}"
         "@${devicePixelRatio}`})()</script>"
         "<div style='background:rgb(200,30,60)'></div>"
         "<div style='background:rgb(20,160,70)'></div>"
         "<div style='background:rgb(40,80,220)'></div>"
         "<div style='background:rgb(250,210,10)'></div>";
}

void SendAll(int connection, const std::string& text) {
  size_t sent = 0;
  while (sent < text.size()) {
    const ssize_t size =
        send(connection, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
    if (size <= 0) {
      return;  // The browser has left.
    }
    sent += static_cast<size_t>(size);
  }
}

}  // namespace

PageServer::PageServer() {
  listener_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  Require(listener_ >= 0, "socket");
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof(address);
  auto* const generic = reinterpret_cast<sockaddr*>(&address);
  Require(bind(listener_, generic, size) == 0, "bind");
  Require(listen(listener_, SOMAXCONN) == 0, "listen");
  Require(getsockname(listener_, generic, &size) == 0, "getsockname");
  port_ = ntohs(address.sin_port);
  acceptor_ = std::thread([this] { Accept(); });
}

PageServer::~PageServer() {
  Release();
  shutdown(listener_, SHUT_RDWR);
  acceptor_.join();
  for (std::thread& connection : connections_) {
    connection.join();
  }
  close(listener_);
}

std::string PageServer::Url(const std::string& path) const {
  return "http://localhost:" + std::to_string(port_) + path;
}

std::string PageServer::UrlOfOtherSite(const std::string& path) const {
  return "http://127.0.0.1:" + std::to_string(port_) + path;
}

void PageServer::SetPage(const std::string& path, const std::string& html) {
  std::lock_guard lock(mutex_);
  pages_[path] = html;
}

std::string PageServer::PageAt(const std::string& path) {
  std::lock_guard lock(mutex_);
  const auto found = pages_.find(path);
  return found == pages_.end() ? "" : found->second;
}

bool PageServer::WaitForHeldRequest() {
  std::unique_lock lock(mutex_);
  return changed_.wait_for(lock, kPatience, [this] { return held_; });
}

void PageServer::Release() {
  std::lock_guard lock(mutex_);
  released_ = true;
  changed_.notify_all();
}

std::string PageServer::FileContent(size_t size) {
  std::string content(size, '\0');
  for (size_t i = 0; i < size; ++i) {
    content[i] = static_cast<char>(i % 251);  // Zeros and line ends included.
  }
  return content;
}

std::vector<std::string> PageServer::Uploads() {
  std::lock_guard lock(mutex_);
  return uploads_;
}

std::string PageServer::Response(const std::string& path,
                                 const std::string& request) {
  std::string status = "200 OK";
  std::string headers;
  std::string body = PageAt(path);
  if (!body.empty()) {
    // What the test has set comes before everything else.
  } else if (path.starts_with("/page/")) {
    body = Page(path.substr(6));
  } else if (path == "/quarters") {
    body = QuartersPage();
  } else if (path.starts_with("/color/")) {
    body = ColorPage(path.substr(7));
  } else if (path == "/animated") {
    body = Page("animated",
                "let n=0;const step=()=>{n=(n+1)%200;document.documentElement"
                ".style.background=`rgb(${n},0,0)`;requestAnimationFrame(step)"
                "};step()");
  } else if (path == "/tone") {
    // Plays a tone from the first click on.
    body = Page("tone",
                "onclick=()=>{const context=new AudioContext();const tone="
                "context.createOscillator();tone.connect(context.destination);"
                "tone.start()}");
  } else if (path == "/empty") {
    status = "204 No Content";
  } else if (path == "/select") {
    body = SelectPage();
  } else if (path == "/opener") {
    body = OpenerPage();
  } else if (path == "/writer") {
    body = Page("writer",
                "onclick=()=>{const page=open('').document;page.write('<title>"
                "written</title><style>body{background:blue}</style>');page"
                ".close()}");
  } else if (path == "/blank-opener") {
    body = Page("blank-opener", "onclick=()=>open('')");
  } else if (path == "/child") {
    body = ChildPage();
  } else if (path == "/link") {
    body = Page("link") + "<a href=/page/next style='position:fixed;inset:0'>";
  } else if (path == "/held") {
    body = Page("held");
  } else if (path == "/half") {
    body = Page("half") + "<p>Not all<p>" + std::string(kHalfPage, 'x') +
           "<p>And here";
  } else if (path.starts_with("/moved/")) {
    status = "302 Found";
    headers = "Location: " + path.substr(6) + "\r\n";
  } else if (path == "/to-login") {
    status = "302 Found";
    headers = "Location: " + Url("/login/a") + "\r\n";
  } else if (path == "/login-elsewhere/a") {
    // Takes that login, and leads to a page that wants another one.
    status = "401 Unauthorized";
    headers = "WWW-Authenticate: Basic realm=\"Gate\"\r\n";
    body = Page("gate");
    if (!HeaderOf(request, "Authorization").empty()) {
      status = "302 Found";
      headers = "Location: /login/a\r\n";
    }
  } else if (path.starts_with("/login/")) {
    // "ann:hunter2" in base64.
    if (HeaderOf(request, "Authorization") == "Basic YW5uOmh1bnRlcjI=") {
      body = Page("welcome");
    } else {
      status = "401 Unauthorized";
      headers = "WWW-Authenticate: Basic realm=\"Shop\"\r\n";
      body = Page("closed");
    }
  } else if (path == "/set-cookie") {
    headers = "Set-Cookie: test=yes; Path=/\r\n";
    body = Page("set");
  } else if (path == "/cookie") {
    body = Page(CookiesOf(request));
  } else if (path == "/hang") {
    body = Page("hang", "onbeforeunload=onpagehide=()=>{for(;;);}");
  } else if (path == "/upload") {
    std::lock_guard lock(mutex_);
    uploads_.push_back(BodyOf(request));
    body = Page("uploaded");
  } else {
    status = "404 Not Found";
    body = Page("missing");
  }
  return "HTTP/1.1 " + status + "\r\n" + headers +
         "Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
         "Connection: close\r\nContent-Length: " +
         std::to_string(body.size()) + "\r\n\r\n" + body;
}

// |path| is /KIND/SIZE/NAME.
void PageServer::ServeFile(int connection, const std::string& path) {
  const size_t size_at = path.find('/', 1) + 1;
  const size_t name_at = path.find('/', size_at) + 1;
  const size_t size = std::stoul(path.substr(size_at));
  const std::string content = FileContent(size);
  SendAll(connection,
          "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
          "Content-Disposition: attachment; filename=\"" +
              path.substr(name_at) +
              "\"\r\nCache-Control: no-store\r\nConnection: close\r\n"
              "Content-Length: " +
              std::to_string(size) + "\r\n\r\n" + content.substr(0, size / 2));
  if (path.starts_with("/cut-off/")) {
    return;
  }
  if (path.starts_with("/slow/")) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return released_; });
  }
  SendAll(connection, content.substr(size / 2));
}

void PageServer::Accept() {
  while (true) {
    const int connection = accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC);
    if (connection < 0) {
      return;
    }
    connections_.emplace_back([this, connection] { Serve(connection); });
  }
}

void PageServer::Serve(int connection) {
  // A browser may open connections that it does not use.
  const timeval limit{10, 0};
  setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
  const std::string request = ReadRequest(connection);
  if (!request.empty()) {
    const std::string path = PathOf(request);
    if (path.starts_with("/download/") || path.starts_with("/cut-off/") ||
        path.starts_with("/slow/")) {
      ServeFile(connection, path);
      close(connection);
      return;
    }
    const std::string response = Response(path, request);
    const size_t held_back = std::min(response.size(), kHalfPage / 2);
    const size_t at_once = path == "/half"   ? response.size() - held_back
                           : path == "/held" ? 0
                                             : response.size();
    SendAll(connection, response.substr(0, at_once));
    if (at_once < response.size()) {
      std::unique_lock lock(mutex_);
      held_ = true;
      changed_.notify_all();
      changed_.wait(lock, [this] { return released_; });
    }
    SendAll(connection, response.substr(at_once));
  }
  close(connection);
}

}  // namespace t1000
