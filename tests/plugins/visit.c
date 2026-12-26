/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */

/*
 * A plugin in plain C, as an example and for the tests. Its command
 * "visit-c.run" goes to a URL in a session of its own and returns what tab.goto
 * did. If its configuration has a "url", it goes there at the start and logs
 * the result. It logs the events about sessions and tabs, too.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "t1000/plugin.h"

#define ID "visit-c"

typedef struct plugin {
  t1000_host* host;
  const t1000_host_api* api;
  char* url; /* From the configuration, or NULL. */
} plugin;

/* One visit, which goes from completion to completion. */
typedef struct visit {
  plugin* owner;
  uint64_t call; /* The call to answer, 0 for the visit at the start. */
  char* url;
  char* session;
  char* result;
  int32_t outcome;
} visit;

static t1000_string text_of(const char* text) {
  const t1000_string string = {text, strlen(text)};
  return string;
}

static char* copy_text(t1000_string text) {
  char* const copy = malloc(text.size + 1);
  if (!copy) {
    abort();
  }
  if (text.size > 0) {
    memcpy(copy, text.data, text.size);
  }
  copy[text.size] = '\0';
  return copy;
}

/*
 * The string member |name| of |json| as it is written there, with its escapes,
 * or NULL. It stops at any quote, so it only works for simple URLs, without
 * quotes in them. Use a JSON library elsewhere.
 */
static char* copy_member(t1000_string json, const char* name) {
  char* const all = copy_text(json);
  char pattern[64];
  snprintf(pattern, sizeof(pattern), "\"%s\":\"", name);
  const char* const found = strstr(all, pattern);
  char* value = NULL;
  if (found) {
    const char* const start = found + strlen(pattern);
    const t1000_string part = {start, strcspn(start, "\"")};
    value = copy_text(part);
  }
  free(all);
  return value;
}

static void log_two(plugin* self,
                    const char* first,
                    t1000_string second,
                    t1000_string third) {
  char line[4096];
  const int size =
      snprintf(line, sizeof(line), "%s%.*s %.*s", first, (int)second.size,
               second.data, (int)third.size, third.data);
  if (size > 0) {
    self->api->log(self->host, T1000_LOG_INFO, text_of(line));
  }
}

static void finish_visit(visit* current) {
  plugin* const self = current->owner;
  if (current->call) {
    self->api->reply(self->host, current->call, current->outcome,
                     text_of(current->result));
  } else {
    log_two(self, "visited: ",
            text_of(current->outcome == T1000_RESULT ? "result" : "error"),
            text_of(current->result));
  }
  free(current->url);
  free(current->session);
  free(current->result);
  free(current);
}

/* Keeps what the visit returns, unless there is something already. */
static void keep_result(visit* current, int32_t outcome, t1000_string json) {
  if (!current->result) {
    current->outcome = outcome;
    current->result = copy_text(json);
  }
}

static void call_next(visit* current,
                      const char* command,
                      const char* parameters,
                      t1000_completion done) {
  plugin* const self = current->owner;
  if (self->api->call(self->host, text_of(command), text_of(parameters), NULL,
                      done, current, NULL) != T1000_OK) {
    keep_result(current, T1000_ERROR,
                text_of("{\"code\":\"shutting-down\","
                        "\"message\":\"T1000 is shutting down.\"}"));
    finish_visit(current);
  }
}

static void on_session_closed(void* user_data,
                              int32_t outcome,
                              t1000_string json) {
  visit* const current = user_data;
  keep_result(current, outcome, json);
  finish_visit(current);
}

static void close_session(visit* current) {
  char parameters[256];
  snprintf(parameters, sizeof(parameters), "{\"session\":\"%s\"}",
           current->session);
  call_next(current, "session.close", parameters, on_session_closed);
}

static void on_loaded(void* user_data, int32_t outcome, t1000_string json) {
  visit* const current = user_data;
  keep_result(current, outcome, json);
  close_session(current);
}

static void on_tab_open(void* user_data, int32_t outcome, t1000_string json) {
  visit* const current = user_data;
  if (outcome != T1000_RESULT) {
    keep_result(current, outcome, json);
    close_session(current);
    return;
  }
  char* const tab = copy_member(json, "tab");
  const size_t size = strlen(current->url) + strlen(tab) + 32;
  char* const parameters = malloc(size);
  if (!parameters) {
    abort();
  }
  snprintf(parameters, size, "{\"tab\":\"%s\",\"url\":\"%s\"}", tab,
           current->url);
  call_next(current, "tab.goto", parameters, on_loaded);
  free(parameters);
  free(tab);
}

static void on_session_open(void* user_data,
                            int32_t outcome,
                            t1000_string json) {
  visit* const current = user_data;
  if (outcome != T1000_RESULT) {
    keep_result(current, outcome, json);
    finish_visit(current);
    return;
  }
  current->session = copy_member(json, "session");
  char parameters[256];
  snprintf(parameters, sizeof(parameters), "{\"session\":\"%s\"}",
           current->session);
  call_next(current, "tab.open", parameters, on_tab_open);
}

/* Takes |url|. */
static void start_visit(plugin* self, uint64_t call, char* url) {
  visit* const current = calloc(1, sizeof(visit));
  if (!current) {
    abort();
  }
  current->owner = self;
  current->call = call;
  current->url = url;
  call_next(current, "session.open", "{\"name\":\"" ID "\"}", on_session_open);
}

static t1000_status start(void* data) {
  plugin* const self = data;
  t1000_status status = self->api->subscribe(self->host, text_of("session."));
  if (status == T1000_OK) {
    status = self->api->subscribe(self->host, text_of("tab."));
  }
  if (status == T1000_OK) {
    status = self->api->register_command(
        self->host, text_of(ID ".run"),
        text_of("Goes to a URL in a session of its own."),
        text_of("{\"type\":\"object\",\"properties\":{\"url\":{\"type\":"
                "\"string\"}},\"required\":[\"url\"],"
                "\"additionalProperties\":false}"),
        T1000_FOR_AGENTS, T1000_PAGE_NONE);
  }
  if (status != T1000_OK) {
    self->api->set_error(self->host, text_of("T1000 refused the set-up"));
    return status;
  }
  if (self->url) {
    start_visit(self, 0, self->url);
    self->url = NULL;
  }
  return T1000_OK;
}

static void stop(void* data) {
  plugin* const self = data;
  self->api->log(self->host, T1000_LOG_INFO, text_of("stopped"));
  free(self);
}

static void on_event(void* data, t1000_string name, t1000_string json) {
  log_two(data, "event: ", name, json);
}

static void on_command(void* data,
                       uint64_t call,
                       t1000_string command,
                       t1000_string parameters,
                       const t1000_caller* caller) {
  (void)command; /* There is only one. */
  (void)caller;
  start_visit(data, call, copy_member(parameters, "url"));
}

static const t1000_plugin_api functions = {
    sizeof(t1000_plugin_api), 0, start, stop, on_event, on_command, NULL};

static t1000_status create(t1000_host* host,
                           const t1000_host_api* api,
                           t1000_string config,
                           const t1000_plugin_api** functions_out,
                           void** self_out) {
  plugin* const self = calloc(1, sizeof(plugin));
  if (!self) {
    return T1000_E_FAILED;
  }
  self->host = host;
  self->api = api;
  self->url = copy_member(config, "url");
  *functions_out = &functions;
  *self_out = self;
  return T1000_OK;
}

T1000_EXPORT const t1000_entry t1000_plugin_entry = {sizeof(t1000_entry),
                                                     T1000_INTERFACE_VERSION,
                                                     T1000_INTERFACE_VERSION,
                                                     0,
                                                     T1000_STRING(ID),
                                                     T1000_STRING("1.0"),
                                                     create};
