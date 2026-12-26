/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */

/*
 * What tabs play, for T1000 plugins. An additional part of the host, version 0:
 *
 *   const t1000_sound_api* sound =
 *       api->get_api(host, (t1000_string)T1000_STRING(T1000_SOUND));
 *
 * It is NULL if this T1000 does not have it. Read plugin.h first: what it says
 * about threads, text, tables and errors holds here, too. Version 0 is as
 * unstable as version 0 of the interface.
 *
 * T1000 plays nothing on this machine. A plugin that listens to a tab gets its
 * sound in short pieces while the page plays something. There may be holes: the
 * times tell, and a plugin that is busy for longer than about a second misses
 * what comes meanwhile.
 *
 * While the session has a blindfold there is no sound: none comes after the
 * event "blindfold.on". What was made in that time never comes, also not
 * afterwards. As pages make sound before it is played, it starts again only a
 * moment after the blindfold.
 *
 * All times are in microseconds on the clock CLOCK_MONOTONIC, the same as those
 * of pictures.h.
 */
#ifndef T1000_SOUND_H_
#define T1000_SOUND_H_

#include <stddef.h>
#include <stdint.h>

#include "t1000/plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The name for get_api(). */
#define T1000_SOUND "t1000.sound/0"

typedef struct t1000_sound {
  /* When the tab played the first sample. */
  int64_t time_us;
  /*
   * |frames| samples of the first channel, then those of the next, mostly
   * between -1 and 1.
   */
  const float* samples;
  /* Samples per second in each channel. */
  int32_t rate;
  int32_t channels;
  int32_t frames;
  /* 0. */
  int32_t reserved;
} t1000_sound;

/*
 * Gets a piece of sound.
 *
 * Thread: the delivery thread, in the order of events and commands.
 * |user_data| is what the plugin gave to listen(). In the last call, |sound| is
 * NULL: the tab is gone, there never was one, or the plugin has let go of it.
 * That is the place to free |user_data|.
 * |sound| and its samples are valid until this returns.
 */
typedef void (*t1000_on_sound)(void* user_data, const t1000_sound* sound);

/*
 * The functions may be called from any thread, and none of them waits. |host|
 * must be the plugin's own. The table stays valid until the process ends.
 */
typedef struct t1000_sound_api {
  /* The size of T1000's table in bytes. */
  uint32_t struct_size;
  /* 0. */
  uint32_t reserved;

  /*
   * Listens to |tab| from now on. |*listener| is set to a number for
   * unlisten(), before |on_sound| is called.
   *
   * If this returns anything but T1000_OK, |on_sound| is not called. Those a
   * plugin still listens to when it stops end just before its stop().
   *
   * When: from start() on, until T1000 shuts down.
   * Returns: T1000_OK; T1000_E_INVALID if |on_sound| or |listener| is NULL;
   * T1000_E_NOT_RUNNING.
   */
  t1000_status (*listen)(t1000_host* host,
                         t1000_string tab,
                         t1000_on_sound on_sound,
                         void* user_data,
                         uint64_t* listener);

  /*
   * Lets go of the tab. The last call follows, maybe after others that are on
   * their way. Does nothing if that has been already.
   */
  void (*unlisten)(t1000_host* host, uint64_t listener);
} t1000_sound_api;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* T1000_SOUND_H_ */
