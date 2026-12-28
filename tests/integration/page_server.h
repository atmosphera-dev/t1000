// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef T1000_TESTS_INTEGRATION_PAGE_SERVER_H_
#define T1000_TESTS_INTEGRATION_PAGE_SERVER_H_

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace t1000 {

// A web server on localhost for the tests:
//   /page/NAME   a page titled NAME
//   /color/NAME  a page titled NAME with that CSS background color
//   /animated    a page that changes its color all the time
//   /quarters    four areas: rgb(200,30,60) and rgb(20,160,70), and below them
//                rgb(40,80,220) and rgb(250,210,10). Titled after the size
//                the page sees, like "1280x800@1"
//   /select      a select box in the middle of an rgb(200,30,60) page. Its list
//                is rgb(20,160,70)
//   /opener      opens /child when clicked, and is then titled "has child", or
//                "child closed" once that is gone
//   /writer      opens a window without an address when clicked, and writes a
//                blue page titled "written" into it
//   /blank-opener  opens a window without an address when clicked
//   /child       a blue page titled "child of " and its opener's title
//   /link        one link that fills the page
//   /empty       no page: status 204
//   /missing     the same with status 404
//   /set-cookie  sets a cookie
//   /cookie      a page titled with the cookies the browser sent, or "none"
//   /held        does not answer until Release()
//   /half        a page titled "half". What comes after "Not all" waits
//                for Release()
//   /login/PATH  a page titled "welcome", for the user ann with the password
//                hunter2. Others get status 401
//   /login-elsewhere/a  wants any login for "Gate", and then sends the browser
//                on to /login/a
//   /to-login   sends the browser on to /login/a at Url(), also from the other
//               site
//   /moved/PATH  sends the browser on to /PATH
//   /hang        a page that never finishes unloading
//   /download/SIZE/NAME  a file to download, with FileContent(SIZE)
//   /cut-off/SIZE/NAME   the same, but the connection ends in the middle
//   /slow/SIZE/NAME      the same, but the second half waits for Release()
//   /upload      keeps the body of a POST request, and is titled "uploaded"
// What other paths show is up to the test.
class PageServer {
 public:
  static std::string FileContent(size_t size);

  PageServer();
  PageServer(const PageServer&) = delete;
  PageServer& operator=(const PageServer&) = delete;
  ~PageServer();

  std::string Url(const std::string& path) const;
  // The same path at an address that is another site for a browser.
  std::string UrlOfOtherSite(const std::string& path) const;

  // |html| is what |path| shows from now on.
  void SetPage(const std::string& path, const std::string& html);
  // The bodies posted to /upload so far.
  std::vector<std::string> Uploads();

  // False if the browser has not asked for /held or /half in time.
  bool WaitForHeldRequest();
  void Release();

 private:
  void Accept();
  void Serve(int connection);
  void ServeFile(int connection, const std::string& path);
  // What the test has set for |path|, or "".
  std::string PageAt(const std::string& path);
  std::string Response(const std::string& path, const std::string& request);

  int listener_ = -1;
  int port_ = 0;
  std::mutex mutex_;
  std::condition_variable changed_;
  bool held_ = false;                         // Guarded by |mutex_|.
  bool released_ = false;                     // Guarded by |mutex_|.
  std::map<std::string, std::string> pages_;  // Guarded by |mutex_|.
  std::vector<std::string> uploads_;          // Guarded by |mutex_|.
  std::vector<std::thread> connections_;  // Used by |acceptor_| until it ends.
  std::thread acceptor_;
};

}  // namespace t1000

#endif  // T1000_TESTS_INTEGRATION_PAGE_SERVER_H_
