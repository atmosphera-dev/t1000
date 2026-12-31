/* SPDX-FileCopyrightText: 2026 Alex Indigo */
/* SPDX-License-Identifier: AGPL-3.0-or-later */

/*
 * The T1000 plugin interface, version 0.
 *
 * VERSION 0 IS UNSTABLE. Any T1000 release may change it. Build a plugin
 * against this header from the T1000 release that will load it.
 *
 * A plugin is a shared library for Linux x64 that exports one symbol,
 * t1000_plugin_entry. It needs this header (C11 or C++) and nothing else of
 * T1000; do not link it to T1000. T1000 loads the plugins its configuration
 * names, in that order. It never unloads one, so the code and the static data
 * of a plugin stay valid until the process ends.
 *
 * THE LIFE OF A PLUGIN
 *
 *   create()   once. Reads the configuration and makes the plugin's state.
 *   start()    once, right after create() worked. Registers commands,
 *              subscribes to events, starts threads.
 *   on_event(), on_command() and the completions of the plugin's own calls,
 *              while it runs.
 *   stop()     once, as the last call of all. Only if start() worked.
 *
 * T1000 starts the next plugin when start() has returned. If create() or
 * start() fails, T1000 stops the plugins it has started and exits. It calls
 * nothing of the plugin that failed any more, neither stop() nor a completion.
 *
 * THREADS
 *
 * Every plugin has a thread of its own, its delivery thread. T1000 calls all
 * functions of a plugin on that thread: one at a time, in the order in which
 * things happened, and never from inside a function of the host. A plugin
 * function that takes long holds up what comes after it for this plugin, and
 * nothing else, except that create() and start() hold up the start of T1000 and
 * stop() holds up its end. T1000 sets no time limit.
 *
 * NEVER WAIT in a plugin function for a completion, an event or a command: they
 * arrive on the same thread, so the wait would not end. Go on in the
 * completion, or wait on a thread of the plugin's own.
 *
 * The functions of the host may be called from any thread, also at the same
 * time and from inside plugin functions. They only hand work over: none of them
 * waits for a page, for another plugin or for the plugin itself.
 *
 * STRINGS AND JSON
 *
 * Text is UTF-8 with a length, see t1000_string. Whoever passes text keeps
 * owning it. The receiver, T1000 or plugin, may read it until the function it
 * was passed to returns, and copies what it needs for longer. No memory changes
 * hands anywhere in this interface.
 *
 * JSON text is one complete value as in RFC 8259, without comments.
 *
 * TABLES
 *
 * Functions are passed in tables that start with their size in bytes. New
 * functions are only ever added at the end. Before using a function that was
 * not in the first release of a version, check that struct_size covers it.
 *
 * ERRORS
 *
 * No C++ exception, Rust panic or longjmp() may leave a plugin function or a
 * completion; it would end the process. Plugins run inside T1000 with all its
 * rights: a plugin that crashes takes T1000 with it.
 */
#ifndef T1000_PLUGIN_H_
#define T1000_PLUGIN_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The version of the interface in this header. */
#define T1000_INTERFACE_VERSION 0

/*
 * UTF-8 text of |size| bytes. It does not end with a zero byte. |data| may be
 * NULL if |size| is 0. See "Strings and JSON" above for how long it is valid.
 */
typedef struct t1000_string {
  const char* data;
  size_t size;
} t1000_string;

/* Initializes a t1000_string from a string literal. */
#define T1000_STRING(literal) {(literal), sizeof(literal) - 1}

/*
 * What a function returns. Zero is success, all failures are negative. Treat an
 * unknown negative value as a failure: more may be added.
 */
typedef int32_t t1000_status;

#define T1000_OK 0
/* For plugins: create() or start() did not work. See set_error(). */
#define T1000_E_FAILED (-1)
/* An argument is wrong. T1000 has written the reason to its log. */
#define T1000_E_INVALID (-2)
/* start() has not been called yet, or T1000 is shutting down. */
#define T1000_E_NOT_RUNNING (-3)
/* There is already a command of this name. */
#define T1000_E_EXISTS (-4)
/* This plugin has no such call to answer: it never got it, or has answered. */
#define T1000_E_NO_CALL (-5)

/* The levels of log(). */
#define T1000_LOG_ERROR 1
#define T1000_LOG_WARNING 2
#define T1000_LOG_INFO 3

/*
 * For whom a command is called. Two callers with the same label and kind are
 * the same one: what one of them may do or see, so may the other.
 */
typedef struct t1000_caller {
  /* A name for people to read, like that of an MCP client. Not empty. */
  t1000_string label;
  /* T1000_AGENT or T1000_PERSON. */
  int32_t kind;
  /* Must be 0. */
  uint32_t reserved;
} t1000_caller;

#define T1000_AGENT 0
#define T1000_PERSON 1

/*
 * Who a command is for. T1000 does not refuse calls of the others: this tells
 * those who offer commands to somebody, like the MCP plugin, which ones to
 * show.
 */
/* Agents, and people as well. */
#define T1000_FOR_AGENTS 0
/* People only. */
#define T1000_FOR_PEOPLE 1
/* Plugins and other programs. */
#define T1000_FOR_PLUGINS 2

/*
 * What a command has to do with a page. While a session has a blindfold, agents
 * get nothing of its pages. T1000 applies this to calls whose parameters name
 * the session, one of its tabs or a popup as "session", "tab" or "popup".
 */
/* Nothing: its results never tell of a page. */
#define T1000_PAGE_NONE 0
/* Its results tell of a page. Agents cannot call it under a blindfold. */
#define T1000_PAGE_SEE 1
/*
 * It does something to a page. Only who has control can call it, see
 * "control.*" below, and under a blindfold agents are not told what came of it.
 */
#define T1000_PAGE_ACT 2

/*
 * How a call to a command ended, and what its JSON text is then:
 *
 *   T1000_RESULT  an object, the command's result.
 *   T1000_ERROR   {"code": "not-ready", "message": "Wait until ..."}, and maybe
 *                 "details" with any value. The code is a short word for
 *                 programs, of lower-case letters, digits and "-", starting
 * with a letter. The message tells a person or an agent what to do.
 */
#define T1000_RESULT 0
#define T1000_ERROR 1

/*
 * The completion of a call the plugin made with call().
 *
 * Thread: the delivery thread of the plugin that made the call.
 * May block: as any plugin function, see "Threads" above.
 * |user_data| is what the plugin gave to call(). T1000 does not look at it, and
 * does not use it after this.
 * |outcome| is T1000_RESULT or T1000_ERROR, and |json| the text for it, valid
 * until this function returns.
 */
typedef void (*t1000_completion)(void* user_data,
                                 int32_t outcome,
                                 t1000_string json);

/*
 * T1000, as one plugin sees it. Each plugin gets its own and passes it to every
 * function of the host. It stays valid until the process ends, also after
 * stop() and after a failed start.
 */
typedef struct t1000_host t1000_host;

/*
 * The functions of the host. All of them may be called from any thread and none
 * of them blocks, see "Threads" above. |host| must be the plugin's own.
 *
 * The table stays valid and unchanged until the process ends.
 */
typedef struct t1000_host_api {
  /* The size of T1000's table in bytes. */
  uint32_t struct_size;
  /* The version in use, within the range the plugin's entry gives. */
  uint32_t interface_version;

  /*
   * Writes |message| to T1000's log, with the plugin's ID. |level| is one of
   * T1000_LOG_*; an unknown one counts as T1000_LOG_INFO.
   *
   * When: always, also in create() and after stop().
   */
  void (*log)(t1000_host* host, int32_t level, t1000_string message);

  /*
   * Says why create() or start() is about to return a failure. T1000 shows
   * |message| to the person who started it. The last one counts. Otherwise this
   * does nothing.
   *
   * When: before create() or start() returns.
   */
  void (*set_error)(t1000_host* host, t1000_string message);

  /*
   * Returns the table of an additional part of the host, or NULL if this T1000
   * does not have it. |id| names the part and its version, like "t1000.NAME/1".
   * A returned table stays valid until the process ends; its own documentation
   * says what is in it. There are "t1000.pictures/0", "t1000.sound/0" and
   * "t1000.page-log/0", see pictures.h, sound.h and page_log.h.
   *
   * When: always, also in create().
   */
  const void* (*get_api)(t1000_host* host, t1000_string id);

  /*
   * From now on, on_event() gets every event whose name starts with |prefix|:
   * "tab." for all events about tabs, "" for all there are. May be called
   * several times; an event that fits several prefixes still arrives once.
   * There is no way to unsubscribe.
   *
   * The events and their JSON objects:
   *
   *   session.ended   {session, reason, engine_reason}: a session is gone, with
   *                   all of its tabs. The reason is "closed", "idle",
   *                   "shutdown" or "failed" (it crashed).
   *   tab.ended       {session, tab, reason, engine_reason}: a tab is gone,
   *                   and its session goes on.
   *   tab.crashed     {session, tab}: the page crashed. The tab is still there.
   *   page.loaded     {session, tab, status}: a page has loaded, also one that
   *                   nobody asked for. The status is that of HTTP, or 0.
   *   page.failed     {session, tab, error}: a page could not be loaded. The
   *                   error is the browser's, a negative number.
   *   help.*          {session, by, by_kind}: "asked" (with a reason) or
   *                   "withdrawn". by_kind is "agent" or "person".
   *   control.*       {session, by, by_kind}: a person has "taken" control, has
   *                   "given" it back, or has "left" without doing so.
   *   blindfold.*     {session, by, by_kind}: "on" or "off".
   *   tab.cursor      {session, tab, cursor}: the mouse cursor over the tab
   *                   changed. It is a CSS name like "pointer", or "custom".
   *   popup.offered   {session, tab, popup, url}: the page in that tab opened a
   *                   window, which waits to be accepted or refused.
   *   popup.ended     {session, tab, popup}: it is gone before anybody decided.
   *   call.started    {call, plugin, caller, command, session, page_use,
   *                   parameters}: somebody called a command, through the
   *                   plugin with this ID. The caller is {label, kind}, with
   *                   the kind "agent" or "person". The session is the one that
   *                   the parameters name, by itself or through a tab, and is
   *                   missing if they name none. The use is "none", "filter"
   *                   (some of its results tell of a page), "see" or "act", as
   *                   at T1000_PAGE_NONE, and missing if there is no such
   *                   command.
   *   call.finished   {call, result or error, duration_ms}: that call ended.
   *                   The error is as described at T1000_ERROR.
   *   events.dropped  {count}: see on_event().
   *
   * All but "events.dropped" also have "time_us", when it happened, in
   * microseconds on the clock CLOCK_MONOTONIC. All but "tab.cursor" and the
   * last three have a "number", which counts the events of their session. While
   * a session has a blindfold, there are no
   * events about its pages, and "call.started" and "call.finished" have
   * "hidden": true instead of the parameters and of the result or error. So has
   * a call that ends when a blindfold has been turned on or off since its
   * start. A call that names no session counts as one of a session with a
   * blindfold if there is any.
   *
   * A plugin that subscribes to "call." also hears of its own calls. If it
   * makes a call for each of these events, that never ends.
   *
   * When: from start() on, until T1000 shuts down.
   * Returns: T1000_OK; T1000_E_INVALID if the plugin has no on_event();
   * T1000_E_NOT_RUNNING.
   */
  t1000_status (*subscribe)(t1000_host* host, t1000_string prefix);

  /*
   * Offers a command to the other plugins and to programs outside. Its calls
   * arrive in on_command(), maybe before this function has returned. Commands
   * cannot be withdrawn.
   *
   * |name| is the plugin's ID, "." and one or more words joined by ".", each of
   * lower-case letters, digits and "-", starting with a letter:
   * "recorder.start". |description| tells people and agents what the command
   * does. |audience| is one of T1000_FOR_*, and |page_use| one of T1000_PAGE_*.
   *
   * |schema| is a JSON Schema for the parameters. T1000 checks every call
   * against it, so on_command() only gets parameters that fit. For that, it may
   * only use what T1000 checks:
   *
   *   {"type": "object",
   *    "properties": {
   *      "NAME": {"type": "string", "enum": ["a", "b"]},
   *      "NAME": {"type": "integer", "minimum": 0, "maximum": 9},
   *      "NAME": {"type": "boolean", "description": "What it is for."},
   *      "NAME": {"type": "array", "items": {another schema like this one}}},
   *    "required": ["NAME"],
   *    "additionalProperties": false}
   *
   * "enum", "minimum", "maximum", "description" and "required" may be left out.
   * A whole number counts as an integer in any spelling: 8.0 arrives as 8.
   *
   * When: from start() on, until T1000 shuts down.
   * Returns: T1000_OK; T1000_E_INVALID if an argument is not as described, or
   * the plugin has no on_command(); T1000_E_EXISTS; T1000_E_NOT_RUNNING.
   */
  t1000_status (*register_command)(t1000_host* host,
                                   t1000_string name,
                                   t1000_string description,
                                   t1000_string schema,
                                   int32_t audience,
                                   int32_t page_use);

  /*
   * Calls a command of T1000 or of any plugin, also one of the plugin's own.
   * |parameters| is a JSON object, "{}" if there are none. Returns at once; the
   * command runs meanwhile, and several calls run at the same time. The
   * command "command.list" returns all commands with their schemas.
   *
   * |caller| is for whom the plugin calls. NULL: for itself, as an agent whose
   * label is the plugin's ID. For an agent, the result or error of a call that
   * names a session or a tab also has "events": what happened in that session
   * since this agent's last call, if anything did. The plugin itself subscribes
   * instead.
   *
   * If this returns T1000_OK, T1000 calls |done| exactly once with |user_data|:
   * on the delivery thread, and before stop(). When T1000 shuts down, a call
   * that is still open completes with the error "shutting-down". The only
   * exception is a start() that fails, see "The life of a plugin" above.
   * Whatever else is wrong with the call, like an unknown command or wrong
   * parameters, also arrives as an error there.
   *
   * If this returns anything else, |done| is not called.
   *
   * |*number| is set to the number of the call before this returns T1000_OK,
   * for cancel(). It is the one in the events "call.started" and
   * "call.finished". NULL if the plugin does not want it.
   *
   * On any other thread than the delivery thread, |done| may have run before
   * this function returns. |user_data| may be NULL; what it points to must be
   * valid until |done| has run, and |done| is the place to free it.
   *
   * When: from start() on, until T1000 shuts down.
   * Returns: T1000_OK; T1000_E_INVALID if |parameters| is not JSON, |caller| is
   * not as described or |done| is NULL; T1000_E_NOT_RUNNING.
   */
  t1000_status (*call)(t1000_host* host,
                       t1000_string command,
                       t1000_string parameters,
                       const t1000_caller* caller,
                       t1000_completion done,
                       void* user_data,
                       uint64_t* number);

  /*
   * Gives up a call the plugin made. It completes with the error "cancelled",
   * unless its answer is on the way already; |done| runs once in any case. What
   * the call only waits for ends, like "wait". What it has set in motion goes
   * on.
   *
   * |number| is what call() has set. Nothing happens if that call is over, or
   * was not made by this plugin.
   *
   * When: from start() on, until T1000 shuts down.
   * Returns: T1000_OK; T1000_E_NOT_RUNNING.
   */
  t1000_status (*cancel)(t1000_host* host, uint64_t number);

  /*
   * Answers a call that on_command() got. |call| is its number there. |outcome|
   * and |json| are as described at T1000_RESULT and T1000_ERROR.
   *
   * Every call has to be answered once, in on_command() or at any time later:
   * until then its caller waits. If this returns T1000_E_INVALID, the call is
   * still open and needs another answer. T1000_OK means that T1000 has taken
   * the answer; the caller may be gone by then.
   *
   * When: from start() on, until stop() has returned. A call not answered by
   * then ends with the error "shutting-down": when the plugin that made it
   * stops, or at the latest when all plugins have stopped.
   *
   * Returns: T1000_OK; T1000_E_INVALID if |outcome| or |json| is not as
   * described; T1000_E_NO_CALL; T1000_E_NOT_RUNNING.
   */
  t1000_status (*reply)(t1000_host* host,
                        uint64_t call,
                        int32_t outcome,
                        t1000_string json);
} t1000_host_api;

/*
 * The functions of the plugin. T1000 calls them on the delivery thread only,
 * one at a time. They may block, with the effects described under "Threads"
 * above. |self| is what create() returned; T1000 does not look at it.
 *
 * The table must stay valid and unchanged until the process ends: make it
 * static.
 */
typedef struct t1000_plugin_api {
  /* sizeof(t1000_plugin_api), as the plugin was built. */
  uint32_t struct_size;
  /* Must be 0. */
  uint32_t reserved;

  /*
   * Starts the plugin's work. From here on it may use every function of the
   * host. Commands, events and completions arrive after this has returned.
   *
   * Returns T1000_OK. Anything else is a failure: call set_error() before, and
   * leave nothing running, because stop() will not be called.
   *
   * Must not be NULL.
   */
  t1000_status (*start)(void* self);

  /*
   * Ends the plugin's work. All its own calls have completed, new ones are
   * refused, and T1000 calls nothing of the plugin any more after this. Calls
   * it got from on_command() can still be answered until this returns.
   *
   * Must end the plugin's threads, or at least make sure that they do no harm:
   * the process ends soon after. The plugin may free |self|. T1000 stops the
   * plugins in the reverse of the order in which it started them, and closes
   * the browser sessions only after that.
   *
   * Must not be NULL.
   */
  void (*stop)(void* self);

  /*
   * An event the plugin has subscribed to. |name| and |json|, an object, are
   * listed at subscribe(). Both are valid until this returns.
   *
   * At most 1000 events wait for a plugin. If more come while it is busy, the
   * oldest are dropped, and the plugin gets one "events.dropped" with their
   * count in the place where they are missing, whatever it has subscribed to.
   * The events "session.ended", "tab.ended", "blindfold.on" and
   * "blindfold.off", commands and completions are never dropped.
   *
   * May be NULL if the plugin does not subscribe.
   */
  void (*on_event)(void* self, t1000_string name, t1000_string json);

  /*
   * Somebody called a command the plugin has registered. Answer with reply(),
   * now or later, from any thread.
   *
   * |call| is the number to answer to. It is not 0, is never used again, and is
   * the same as in the events "call.started" and "call.finished". |command| is
   * the full name. |parameters| is a JSON object that fits the command's
   * schema. |caller| is for whom the command is called, never NULL. All of
   * these are valid until this returns.
   *
   * May be NULL if the plugin registers no command.
   */
  void (*on_command)(void* self,
                     uint64_t call,
                     t1000_string command,
                     t1000_string parameters,
                     const t1000_caller* caller);

  /*
   * Returns the table of an additional part of the plugin, or NULL if it does
   * not have it: the counterpart of the host's get_api(). A returned table must
   * stay valid until the process ends. |id| is valid until this returns. There
   * is no such part yet, so T1000 does not call this.
   *
   * May be NULL.
   */
  const void* (*get_extension)(void* self, t1000_string id);
} t1000_plugin_api;

/*
 * What T1000 reads first. The entry and its texts must be static data: T1000
 * reads them at any time until the process ends.
 */
typedef struct t1000_entry {
  /* sizeof(t1000_entry), as the plugin was built. */
  uint32_t struct_size;
  /*
   * The oldest and the newest version of the interface the plugin works with.
   * T1000 refuses the plugin if its own is not among them.
   */
  uint32_t interface_min;
  uint32_t interface_max;
  /* Must be 0. */
  uint32_t reserved;

  /*
   * Names the plugin in the log, as a caller, and in front of its commands. A
   * word of lower-case letters, digits and "-", starting with a letter:
   * "recorder". Not a word that T1000's own commands and events start with,
   * like "page" or "session". Two plugins with the same ID cannot run together.
   */
  t1000_string id;

  /* The version of the plugin, for people. Any text but an empty one. */
  t1000_string version;

  /*
   * Makes the plugin's state. T1000 calls this once in a process.
   *
   * Thread: the delivery thread. May block, which holds up the start of T1000.
   *
   * |host| and |api| are for the plugin to keep and stay valid until the
   * process ends. In here, it may only use log(), set_error() and get_api();
   * the other functions return T1000_E_NOT_RUNNING. |config| is the JSON object
   * the configuration has for this plugin, "{}" if it has none. It is valid
   * until this returns.
   *
   * Sets |*plugin| to the plugin's functions, and |*self| to what they are to
   * get. Both are NULL before.
   *
   * Returns T1000_OK. Anything else is a failure: call set_error() before, and
   * leave nothing behind.
   */
  t1000_status (*create)(t1000_host* host,
                         const t1000_host_api* api,
                         t1000_string config,
                         const t1000_plugin_api** plugin,
                         void** self);
} t1000_entry;

/*
 * The one symbol a plugin exports. Define it like this, and build with
 * -fvisibility=hidden so that nothing else is exported:
 *
 *   T1000_EXPORT const t1000_entry t1000_plugin_entry = {
 *       sizeof(t1000_entry),     T1000_INTERFACE_VERSION,
 *       T1000_INTERFACE_VERSION, 0,
 *       T1000_STRING("example"), T1000_STRING("1.0"),
 *       create};
 */
#define T1000_EXPORT __attribute__((visibility("default")))

extern T1000_EXPORT const t1000_entry t1000_plugin_entry;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* T1000_PLUGIN_H_ */
