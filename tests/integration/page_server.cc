// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "page_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace t1000 {
namespace {

// Only a stuck test waits this long.
constexpr std::chrono::seconds kPatience{60};

void Require(bool worked, const char* what) {
  if (!worked) {
    std::perror(what);
    std::abort();
  }
}

// The head of the request. Browsers send no body with GET.
std::string ReadRequest(int connection) {
  std::string request;
  char buffer[4096];
  while (request.find("\r\n\r\n") == std::string::npos) {
    const ssize_t size = recv(connection, buffer, sizeof(buffer), 0);
    if (size <= 0) {
      return "";
    }
    request.append(buffer, static_cast<size_t>(size));
  }
  return request;
}

std::string PathOf(const std::string& request) {
  const size_t start = request.find(' ') + 1;
  return request.substr(start, request.find(' ', start) - start);
}

std::string CookiesOf(const std::string& request) {
  const std::string name = "\r\nCookie: ";
  const size_t start = request.find(name);
  if (start == std::string::npos) {
    return "none";
  }
  const size_t value = start + name.size();
  return request.substr(value, request.find("\r\n", value) - value);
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

// |page| is the body for |path|, if the test has set one.
std::string Response(const std::string& path,
                     const std::string& request,
                     const std::string& page) {
  std::string status = "200 OK";
  std::string headers;
  std::string body;
  if (!page.empty()) {
    body = page;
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
  } else if (path == "/set-cookie") {
    headers = "Set-Cookie: test=yes; Path=/\r\n";
    body = Page("set");
  } else if (path == "/cookie") {
    body = Page(CookiesOf(request));
  } else if (path == "/hang") {
    body = Page("hang", "onbeforeunload=onpagehide=()=>{for(;;);}");
  } else {
    status = "404 Not Found";
    body = Page("missing");
  }
  return "HTTP/1.1 " + status + "\r\n" + headers +
         "Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
         "Connection: close\r\nContent-Length: " +
         std::to_string(body.size()) + "\r\n\r\n" + body;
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
    if (path == "/held") {
      std::unique_lock lock(mutex_);
      held_ = true;
      changed_.notify_all();
      changed_.wait(lock, [this] { return released_; });
    }
    SendAll(connection, Response(path, request, PageAt(path)));
  }
  close(connection);
}

}  // namespace t1000
