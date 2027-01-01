/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */

/*
 * What the pages of tabs say in their console and what they load, for T1000
 * plugins. An additional part of the host, version 0:
 *
 *   const t1000_page_log_api* log =
 *       api->get_api(host, (t1000_string)T1000_STRING(T1000_PAGE_LOG));
 *
 * It is NULL if this T1000 does not have it. Read plugin.h first: what it says
 * about threads, text, tables and errors holds here, too. Version 0 is as
 * unstable as version 0 of the interface.
 *
 * To follow a tab costs its pages time, because the browser then tells T1000 of
 * every message and request. That goes on after the plugin has let go of it. A
 * page that writes thousands of messages gets slower.
 *
 * What came from under a blindfold never comes, nor does a request that was
 * under way while one was on. What came just before may arrive a moment after
 * the event "blindfold.on"; the times tell.
 */
#ifndef T1000_PAGE_LOG_H_
#define T1000_PAGE_LOG_H_

#include <stddef.h>
#include <stdint.h>

#include "t1000/plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The name for get_api(). */
#define T1000_PAGE_LOG "t1000.page-log/0"

/*
 * Gets what is new, gathered for a tenth of a second or longer, as a JSON
 * object. All members may be missing:
 *
 *   messages  A list of {level, text, at, count, time_us}: what "console.read"
 *             tells, and when it was said. Equal ones within some milliseconds
 *             are there once, with "count" and the time of the first.
 *   requests  A list of {request, method, url, kind, pending, status, error,
 *             type, transferred, ms, from_cache, time_us}: what "network.list"
 *             tells, and when it began. "transferred" counts bytes over the
 *             connection, not the decoded body's size. The same request comes
 *             again when more is known, until it is not "pending" any more,
 *             always with the same "time_us". If a blindfold comes in between,
 *             it does not come again.
 *   listening A list of {on, time_us}: whether T1000 hears the tab since then.
 *             The first one is for all the time since follow(). It comes when
 *             the tab has its first page. If it is off, the browser refuses, or
 *             a page has said something of more than 64 MiB. T1000 tries again
 *             with the next page. Only this tells a tab that is silent from one
 *             that is not heard. That a tab closes is no news here.
 *   lost      A list of {messages, errors, requests, failed, unknown, time_us}:
 *             how much is missing here, because it came faster than anybody
 *             could take it. Each is for a tenth of a second from "time_us" on.
 *             There are at most 100, and the last one has all that is left.
 *             The "errors", with warnings, are among the messages, and the
 *             "failed" ones among the requests. Nobody knows what the "unknown"
 *             ones were.
 *
 * All times are in microseconds on the clock CLOCK_MONOTONIC. If the page is
 * already there, the messages it has written before may come as well.
 *
 * Thread: the delivery thread, in the order of events and commands.
 * |user_data| is what the plugin gave to follow(). In the last call, the data
 * of |json| is NULL: the tab is gone, there never was one, or the plugin has
 * let go of it. That is the place to free |user_data|. |json| is valid until
 * this returns.
 */
typedef void (*t1000_on_page_log)(void* user_data, t1000_string json);

/*
 * The functions may be called from any thread, and none of them waits. |host|
 * must be the plugin's own. The table stays valid until the process ends.
 */
typedef struct t1000_page_log_api {
  /* The size of T1000's table in bytes. */
  uint32_t struct_size;
  /* 0. */
  uint32_t reserved;

  /*
   * Follows |tab| from now on. |*follower| is set to a number for unfollow(),
   * before |on_log| is called.
   *
   * If this returns anything but T1000_OK, |on_log| is not called. Those a
   * plugin still follows when it stops end just before its stop().
   *
   * When: from start() on, until T1000 shuts down.
   * Returns: T1000_OK; T1000_E_INVALID if |on_log| or |follower| is NULL;
   * T1000_E_NOT_RUNNING.
   */
  t1000_status (*follow)(t1000_host* host,
                         t1000_string tab,
                         t1000_on_page_log on_log,
                         void* user_data,
                         uint64_t* follower);

  /*
   * Lets go of the tab. The last call follows, maybe after others that are on
   * their way. Does nothing if that has been already.
   */
  void (*unfollow)(t1000_host* host, uint64_t follower);
} t1000_page_log_api;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* T1000_PAGE_LOG_H_ */
