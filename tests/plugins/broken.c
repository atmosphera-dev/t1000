/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */

/*
 * Plugins that T1000 must refuse. The build makes one library for each value of
 * BROKEN: "start" fails to start, "version" needs another interface, "entry"
 * exports nothing, and "library" needs a library that is not there.
 */
#include "t1000/plugin.h"

#define BROKEN_START 1
#define BROKEN_VERSION 2
#define BROKEN_ENTRY 3
#define BROKEN_LIBRARY 4

#if BROKEN == BROKEN_VERSION
#define VERSION (T1000_INTERFACE_VERSION + 1)
#else
#define VERSION T1000_INTERFACE_VERSION
#endif

#if BROKEN == BROKEN_ENTRY
#define ENTRY wrong_name
#else
#define ENTRY t1000_plugin_entry
#endif

#if BROKEN == BROKEN_LIBRARY
void absent(void);
#endif

static t1000_host* the_host;
static const t1000_host_api* the_api;

static t1000_status start(void* self) {
  static const t1000_string reason = T1000_STRING("it is broken on purpose");
  (void)self;
#if BROKEN == BROKEN_LIBRARY
  absent();
#endif
  the_api->set_error(the_host, reason);
  return T1000_E_FAILED;
}

static void stop(void* self) {
  static const t1000_string message = T1000_STRING("stopped");
  (void)self;
  the_api->log(the_host, T1000_LOG_ERROR, message);
}

static t1000_status create(t1000_host* host,
                           const t1000_host_api* api,
                           t1000_string config,
                           const t1000_plugin_api** functions_out,
                           void** self_out) {
  static const t1000_plugin_api functions = {
      sizeof(t1000_plugin_api), 0, start, stop, NULL, NULL, NULL};
  (void)config;
  the_host = host;
  the_api = api;
  *functions_out = &functions;
  *self_out = NULL;
  return T1000_OK;
}

T1000_EXPORT const t1000_entry ENTRY = {
    sizeof(t1000_entry), VERSION, VERSION, 0, T1000_STRING("broken"),
    T1000_STRING("1.0"), create};
