/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */

/*
 * What tabs show, for T1000 plugins. An additional part of the host, version 0:
 *
 *   const t1000_pictures_api* pictures =
 *       api->get_api(host, (t1000_string)T1000_STRING(T1000_PICTURES));
 *
 * It is NULL if this T1000 does not have it. Read plugin.h first: what it says
 * about threads, text, tables and errors holds here, too. Version 0 is as
 * unstable as version 0 of the interface.
 *
 * A plugin follows a tab. When the tab has a picture that is new to the plugin,
 * its on_notice() hears of it, and it takes the picture when it wants to. If a
 * newer one comes before that, it takes the place of the older one, so a slow
 * plugin misses pictures and holds up nobody. A page that does not change draws
 * no new pictures.
 *
 * While the session has a blindfold, there are no pictures, and what was drawn
 * in that time never comes, also not afterwards. The first picture after it
 * shows the page as it is then.
 *
 * All times are in microseconds on the clock CLOCK_MONOTONIC.
 */
#ifndef T1000_PICTURES_H_
#define T1000_PICTURES_H_

#include <stddef.h>
#include <stdint.h>

#include "t1000/plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The name for get_api(). */
#define T1000_PICTURES "t1000.pictures/0"

/*
 * Rows of pixels from the top, |stride| bytes from one to the next, also after
 * the last one: |stride| * |height| bytes in all. A pixel has
 * 4 bytes: blue, green, red and alpha, in sRGB, with the colors already
 * multiplied by alpha. A page without a background is transparent; a browser
 * shows it on white.
 */
typedef struct t1000_pixels {
  const uint8_t* data;
  uint64_t stride;
  int32_t width;
  int32_t height;
} t1000_pixels;

/*
 * A picture. It never changes, and its memory is shared with others: do not
 * write to it.
 */
typedef struct t1000_picture {
  /* When the tab showed this first. Never before the one taken last. */
  int64_t time_us;
  t1000_pixels page;
  /* Pixels for each CSS pixel. */
  double scale;
  /*
   * The open list of a <select>, which is not part of the page, and where its
   * upper left corner is, in pixels of the page. It may stick out. If no list
   * is open, |data| is NULL.
   */
  t1000_pixels list;
  int32_t list_x;
  int32_t list_y;
} t1000_picture;

/* What a notice says. Ignore a kind you do not know. */

/* There is a picture to take. The next one is announced once it is taken. */
#define T1000_PICTURE_NEW 1
/* The pictures from now on have another size than those before. */
#define T1000_PICTURE_RESIZED 2
/* A blindfold is on. A picture not taken yet is gone. */
#define T1000_PICTURE_HIDDEN 3
/* It is off again. A new picture is on its way. */
#define T1000_PICTURE_SHOWN 4
/* The tab is gone, there never was one, or the plugin has let go of it. */
#define T1000_PICTURE_ENDED 5

typedef struct t1000_picture_notice {
  /* One of the above. */
  int32_t kind;
  /* 0. */
  int32_t reserved;
  /* When it happened. */
  int64_t time_us;
  /* For NEW and RESIZED, in pixels. Otherwise 0. */
  int32_t width;
  int32_t height;
} t1000_picture_notice;

/*
 * Hears what is new in a tab the plugin follows.
 *
 * Thread: the delivery thread. In the order of events and commands: what comes
 * after the event "blindfold.on" is not from before it.
 * |user_data| is what the plugin gave to follow(). The last notice is always
 * T1000_PICTURE_ENDED, which is the place to free it.
 * |notice| is valid until this returns.
 */
typedef void (*t1000_on_picture)(void* user_data,
                                 const t1000_picture_notice* notice);

/*
 * The functions may be called from any thread. None of them waits, except that
 * take() needs some milliseconds if a graphics card has drawn the page. |host|
 * must be the plugin's own. The table stays valid until the process ends.
 */
typedef struct t1000_pictures_api {
  /* The size of T1000's table in bytes. */
  uint32_t struct_size;
  /* 0. */
  uint32_t reserved;

  /*
   * Follows |tab| from now on. The picture that the tab shows now counts as
   * new.
   * |*follower| is set to a number for the other functions, before anything is
   * announced. If there is no such tab, the only notice is that of the end.
   *
   * If this returns anything but T1000_OK, |on_notice| is not called. A plugin
   * may follow many tabs, and the same tab more than once. Those it still
   * follows when it stops end just before its stop().
   *
   * When: from start() on, until T1000 shuts down.
   * Returns: T1000_OK; T1000_E_INVALID if |on_notice| or |follower| is NULL;
   * T1000_E_NOT_RUNNING.
   */
  t1000_status (*follow)(t1000_host* host,
                         t1000_string tab,
                         t1000_on_picture on_notice,
                         void* user_data,
                         uint64_t* follower);

  /*
   * Lets go of the tab. The notice of the end follows, maybe after others that
   * are on their way. Does nothing if the end has been told already.
   */
  void (*unfollow)(t1000_host* host, uint64_t follower);

  /*
   * Takes the newest picture, or returns NULL if there is none that is new, or
   * if it got lost on the graphics card.
   * Give it back with release(). Until then it costs its memory and nothing
   * else, also when the tab is gone or the plugin has stopped.
   */
  const t1000_picture* (*take)(t1000_host* host, uint64_t follower);

  /* Gives a picture back. It must not be used after this. NULL is fine. */
  void (*release)(t1000_host* host, const t1000_picture* picture);
} t1000_pictures_api;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* T1000_PICTURES_H_ */
