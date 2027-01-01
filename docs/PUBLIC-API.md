# T1000's public API

Any program can use a running T1000: open sessions, go to pages, hear what happens, watch,
and pass on what a person does. This document is all you need to write a client.
[examples/t1000_client.py](examples/t1000_client.py) is a small one in Python that
needs nothing else.

**Protocol version 0 is unstable.** It may change with every release of T1000. The
`hello` below tells a client whether it and T1000 understand each other.

## Connect

Programs on the same machine use a Unix socket. Web pages and programs on other
machines use a WebSocket, if the operator has turned it on. The messages are the same.

### The Unix socket

`t1000 serve` listens on the Unix stream socket `$XDG_RUNTIME_DIR/t1000/api.sock`
(`/run/user/UID/t1000/api.sock` if the variable is not set). There is no token: the
socket is open to programs of the same user and to nobody else.

Each message, in both directions, is one JSON object in UTF-8 with its length in
front: 4 bytes, an unsigned number, most significant byte first. It counts the bytes
of the JSON text only.

```
00 00 00 08  {"id":1}
```

### The WebSocket

It is off unless T1000 was started with `t1000 serve --viewer`, or `api.websocket.enabled` is
`true` in its configuration. T1000 then
writes `$XDG_RUNTIME_DIR/t1000/api.json`, which only the user can read:

```json
{"url": "ws://127.0.0.1:41234/api", "token": "0f3a..."}
```

Both are new after every start, unless the configuration has a `port` and a
`token_file`. T1000 has no TLS; a proxy can add it.

Show the token in one of two ways:

- in the header `Authorization: Bearer TOKEN` of the request that opens the WebSocket;
- as `token` in the parameters of the `hello`, which web pages have to use because
  they cannot set headers.

Each message is one text frame, in both directions. Live pictures come as binary frames. T1000 sends no parts of messages
but accepts them. A client that has not said `hello` 30 seconds after it connected is cut
off, and at most 64 such clients can be there at a time: one more, and the oldest of them
is cut off. T1000 sends a ping after about 2.5 minutes without a sign of life, and cuts the
client off if nothing comes back for as long again. WebSocket libraries answer pings by
themselves while you read.

The same port serves the files of T1000's own viewer, at `/` and a few fixed paths, to
anybody who asks with a `Host` that T1000 knows: there is nothing secret in them. The page
needs the token like any other client, and gets it from its link, which `t1000 viewer`
prints: `http://127.0.0.1:41234/#token=0f3a...`. Browsers do not send the part behind the `#`.

T1000 answers with an HTTP error instead of a WebSocket if something is wrong:

| Status | Meaning |
|---|---|
| 401 | The token in the header is wrong |
| 403 | `Host` is not a name of this machine that T1000 knows (`localhost`, `127.0.0.1`, `[::1]`, the configured `listen` and `hosts`), or `Origin` is there and is neither T1000's own address nor in the configured `origins` |
| 404 | The path is neither `/api` nor a file of the viewer |
| 405 | A file of the viewer can only be fetched |
| 426 | It is not a request for a WebSocket |

| Close code | Meaning |
|---|---|
| 1001 | T1000 stops |
| 1008 | There was an error in the first message, which was sent before |
| 1009 | A message was too long |

### Both

A message to T1000 can have up to 64 MiB (67108864 bytes), and the `hello` up to
64 KiB (65536 bytes). Messages from T1000 have no fixed limit.
The arrays and objects in a message to T1000 can be up to 128 levels deep in each
other, which includes the message itself.

Keep the connection open in both directions as long as you want answers. T1000 takes
the end of either direction for the end of the client.

## Messages

The messages have the shape of JSON-RPC 2.0. Ignore fields you do not know; T1000
does the same.

**Request**, from the client:

```json
{"jsonrpc": "2.0", "id": 7, "method": "tab.goto",
 "params": {"tab": "t-1", "url": "https://example.com/"}}
```

| Field | Meaning |
|---|---|
| `id` | A string or an integer of your choice. The answer has the same one |
| `method` | `hello`, `events.subscribe`, a method of "Live pictures" or "A person's input", or the name of a command |
| `params` | An object. Can be left out if it is empty |

T1000 does not check `jsonrpc`. A request without an `id` is carried out like any
other, but gets no answer, not even an error. The news of a session come to an agent with its next
answer about that session. An `id` of `null` is not allowed. There
are no batches.

**Answer**, from T1000, with either `result` or `error`:

```json
{"jsonrpc": "2.0", "id": 7, "result": {"status": 200, "title": "Example Domain"}}
```

```json
{"jsonrpc": "2.0", "id": 7, "error": {"code": -32000,
 "message": "There is no such tab. Use session.list to see the tabs, or open one with tab.open.",
 "data": {"code": "unknown-tab"}}}
```

`result` is always an object. Requests start in the order you send them and run at the
same time, so answers come in any order. If the next request needs the result of
one, wait for its answer.

**Event**, from T1000, without an `id`:

```json
{"jsonrpc": "2.0", "method": "event",
 "params": {"name": "tab.crashed", "data": {"session": "s-1", "tab": "t-1"}}}
```

Besides `event`, T1000 sends messages about live pictures and input, which are described
there. Ignore others.

## Say hello

The first message must be this request:

```json
{"jsonrpc": "2.0", "id": 1, "method": "hello",
 "params": {"versions": [0], "name": "my-viewer", "kind": "person"}}
```

| Parameter | Meaning |
|---|---|
| `versions` | The protocol versions the client speaks, as integers |
| `name` | What to call the client. Any text that is not empty |
| `kind` | `agent` for a program that works by itself, `person` for one that a person uses |
| `token` | Only for the WebSocket, if the token was not in the header |

```json
{"jsonrpc": "2.0", "id": 1, "result": {"version": 0, "unstable": true,
 "t1000": "0.1.0", "features": ["commands", "events", "pictures", "input"],
 "caller": "my-viewer #3"}}
```

| Result | Meaning |
|---|---|
| `version` | The version to speak from now on: the newest that both know |
| `unstable` | `true` if this version may still change |
| `t1000` | The version of T1000 |
| `features` | What this T1000 offers. `commands`, `events`, `pictures` and `input` are described here. Ignore names you do not know |
| `caller` | The name of this connection inside T1000. No other connection has the same |

If anything is wrong with the first message, T1000 answers with an error and closes
the connection. Requests may follow the `hello` without waiting for its answer. A
second `hello` is an error and changes nothing.

## Commands

Every command of T1000 and its plugins is a method, with its own parameters.
`command.list` describes all there are:

```json
{"commands": [{"name": "tab.close",
  "description": "Closes a tab and returns once it is gone. ...",
  "schema": {"type": "object", "properties": {"tab": {"type": "string"}},
             "required": ["tab"], "additionalProperties": false},
  "audience": "agent"}]}
```

`schema` is the JSON Schema of `params`. `audience` says who the command is meant for:
`agent` (agents, and people as well), `person` (people only) or `internal` (programs).
It is a hint, and T1000 does not refuse calls by it.

These belong to T1000 itself. A `?` marks a parameter that can be left out.

| Command | Parameters | Result |
|---|---|---|
| `session.open` | `storage`? (`memory` or `stateless`), `name`?, `allow_unprotected`?, `pointer`?, `seed`? | `session`, `seed` (see [The mouse](#the-mouse)), `protected`, and if that is `false`, `why_unprotected`; `ad_problem` if the browser has refused to hide all advertisements |
| `session.list` | | `sessions`: a list of `session`, `name`, `storage`, `state`, `protected`, `why_unprotected`, `ad_problem`, `tabs`, `unused_seconds`, `blindfold`, for agents `yours` (whether this one has opened it), and `control` (as `help.status`, without `actions`) while a person has control or is asked to take it |
| `session.protection` | `session` | `filesystem`, `process_coverage`, `scratch`, `sandbox`, `limits`, and `ad_blocking`: `aggressive`, `standard` if the browser has refused that, or `none` if the configuration has turned it off. `graphics`: `draws` is `card` with the `card`, like `/dev/dri/renderD128`, or `cpu` with the reason as `why`. For people |
| `session.close` | `session` | `forced`: `true` if its pages held up the end for too long |
| `tab.open` | `session`, `url`?, `read`?, `width`?, `height`? | `tab`. With `url` also what `tab.goto` returns. If that fails, the tab is open all the same, and the error has it in `details`, too |
| `tab.goto` | `tab`, `url`, `read`? | `status` (HTTP, or 0 if there is none), `title`; once the page has loaded. With `read` the page as `text` instead of the title. If the tab has gone on to another page by then, it is that page, and `status` is left out |
| `tab.back` | `tab`, `read`? | As `tab.goto`. Without `read`, a note says when the old references are gone |
| `tab.forward` | `tab`, `read`? | As `tab.back` |
| `tab.reload` | `tab`, `ignore_cache`?, `read`? | As `tab.goto`. If an agent reloads a page that was open under a blindfold, T1000 goes to its address anew, so that the page does not learn again which one led to it. One that came from a form is asked for without the form then |
| `login.answer` | `tab`, `login`, `user`, `password`, `read`? | As `tab.goto`. For a tab whose page has ended with `login-needed`. `login` is the one named there, in `login.needed` or in `session.list`; it is over when the tab goes elsewhere. Only the server that it is about gets the answer. The user name and the password are `"..."` in events |
| `tab.stop` | `tab`, `read`? | `was_loading`; with `read` the page as `text`, too. Also ends a `login.answer` whose page does not load yet |
| `tab.emulate` | `tab`, `color_scheme`? (`light` or `dark`), `reduced_motion`?, `touch`?, `network`? (`slow` or `offline`), `language`?, `locale`? (for dates and numbers, like `de-DE`), `timezone`? (like `Asia/Tokyo`) | `emulates`: what the tab pretends from now on. Replaces what was there before; with only `tab` it ends. It also ends when the client leaves that has asked for it. The browser has `locale` and `timezone` for all tabs of a site in one process: another open tab can see them, and gets `refused` if it wants its own |
| `tab.resize` | `tab`, `width`, `height`, `scale`? | |
| `tab.close` | `tab` | `forced`; or, if the page asks whether to leave it, `still_open`: `true` and the `dialog`. See "Dialogs" |
| `certificate.accept` | `session`, `scheme`? (`https` or `wss`), `host`, `port`, `address`, `fingerprint`, all from the error `certificate-refused` or the event | `accepted`: exactly this, with all five. Then load the page again |
| `dialog.answer` | `tab`, `accept`, `text`?, `dialog`? | `answer`: `ok` or `cancel`, or `leave` or `stay`, and for a prompt `entered`, the text that was; or the next `dialog`. See "Dialogs" |
| `popup.accept` | `popup`, `width`?, `height`? | `tab`. Only for a window the page opened by itself and offered in `popup.offered`, not for links or element refs |
| `popup.refuse` | `popup` | |
| `page.read` | `tab`, `full`?, `from`?, `ref`?, `interactive`?, `depth`?, `characters`? | `text`, with a `ref` like `e12` for each element one can use. Without `characters`: about 12,000. When cut, `read_on` is T1000's separate continuation hint. With `changes`: `true`, what has changed, followed by the requested part when `from` is given. See "Reading a page again" |
| `page.screenshot` | `tab`, `ref`?, `format`? (`png` or `jpeg`), `max_side`? | `image` (`mime`, and `data` in base64), `pixels`, `area` (`x`, `y`, `width`, `height` in CSS pixels) |
| `page.act` | `tab`, `ref`, `action`, `value`?, `read`? | With `read` the page as `text`, and a `note` if there is something to say, for example that a click has hit something else; so for all of `page.` below. `set-value` on a drop-down list or another list of options chooses the one with this text, or else with this value. If several can be chosen, the others stay |
| `page.click` | `tab`, `x`, `y`, `button`?, `count`?, `held`?, `read`? | |
| `page.move` | `tab`, `x` and `y`, or `path` (a list of `x` and `y`), `held`?, `read`? | |
| `page.drag` | `tab`, `x`, `y`, `to_x`, `to_y`, `held`?, `read`? | |
| `page.scroll` | `tab`, `down`?, `right`?, `ref`?, `read`? | `down` and `right`, those that were asked for: how far it went. `at_end`: `true` if there is no more that way. If the page cannot tell, only a `note` |
| `page.type` | `tab`, `text`, `read`? | |
| `page.press` | `tab`, `keys`, `read`? | For Control+c and Control+x `copied`: whether the page copied anything. Left out under a blindfold |
| `page.run` | `tab`, `script`, `ref`?, `seconds`?, `characters`? | `script` is an expression like `document.title`, or statements: then its value is that of the last one if it is an expression, or what they `return`. `value`: that value as JSON. If that is too long: its start as `text`, with `cut` and `characters` (of all of it) |
| `page.measure` | `tab` | `times` in milliseconds since the load began: `first_byte`, `first_paint`, `ready` (the document), `loaded`, `largest_paint`; those that have not happened are missing. Right after a page was painted, the answer waits until its largest part has stayed the same for 0.2 seconds, at most 1 second. `largest`: `element` and `url` of the largest picture or text. `shifts`: `score` (as in "cumulative layout shift") and the `worst` ones with `score`, `ms` and `elements`. `scripts`: `blocked_ms` (how long the page could not answer its user) and the `busiest` functions with `name`, `url`, `ms` and `times`. `memory`: `script_memory` (bytes that the page's scripts use while they run, not their size), `elements` (how many) |
| `element.read` | `tab`, `ref`, `styles`? (CSS properties, like `color, margin-top`), `characters`? | `html`, and for a long one `cut` and `characters` (of all of it). `box`: `x`, `y`, `width` and `height` in CSS pixels with the border, and `margin`, `border` and `padding` if there are any. `styles`: for each property `value`, `rule` (the selector, `style` for the attribute of that name, or `attributes` for others like `width`), `at` (address and line) and `inherited` |
| `console.read` | `tab`, `level`? (`error` or `warning`), `after`? | `messages`: a list of `number`, `level` (`debug`, `info`, `warning` or `error`), `text`, `at` (address, line and column) and `count`, if there were several like this. `last`: the newest number, for `after`. `left_out`: how many older ones there are, if there are more than 100. `lost`: how many T1000 no longer has |
| `network.list` | `tab`, `failed`?, `kind`? (`document`, `stylesheet`, `image`, `media`, `font`, `script`, `fetch`, `websocket` or `other`), `text`? (a part of the address), `after`? | `requests`: a list of `request` (like `r12`), `method`, `url`, `kind`, `status`, `error`, `type`, `transferred` (bytes over the connection, not the decoded body size), `ms`, and `true` as `pending` or `from_cache`. `last`, `left_out` and `lost` as in `console.read` |
| `network.read` | `tab`, `request`, `part`? (`headers`, `sent` or `received`), `characters`? | For `headers` the request as above, with the headers `sent` and `received`. For the others `text` or `base64`, and for a long text `cut` and `characters` (of all of it) |
| `wait` | `until`, `tab`?, `session`?, `role`?, `text`?, `ref`?, `event`?, `after`?, `seconds`? | What it waited for. For page conditions, an omitted `tab` uses the session's only open tab; with neither handle, the caller's only open tab in sessions it opened. Ambiguous choices still need a tab. Without `seconds` it waits for 30, and for 60 until `help-ended`. For `element`, `role` can be left out, and `text` as a role is plain text and that of headings, links and buttons, but not of a checkbox, for example. If the element does not come, the error names up to three that are like it |
| `events.read` | `session`, `after`? | `list`, and if there is more, `more_after` |
| `download.list` | `session` | `downloads`: a list of `download`, `tab`, `name`, `type`, `url`, `state`, `size`, `reason` |
| `download.read` | `session`, `download`, `offset`?, `size`? | `text` or `base64`, `offset`, `file_size`, and if there is more, `next_offset` |
| `download.remove` | `session`, `download` | |
| `files.answer` | `session`, `picker`, `files`: a list of `name`, `text` or `base64`, `type`? | `next` |
| `files.refuse` | `session`, `picker` | |
| `clipboard.read` | `session` | `text`, `html`, or `empty`. After a click on a page's own "Copy" button, wait for the event `clipboard.written` first |
| `clipboard.write` | `session`, `text`, `html`? | |
| `help.ask` | `session`, `reason`, `private`?, `seconds`? | As `help.status`. For agents. With `private`: `true`, the blindfold is on before the request is shown. Waits for control to be given back, at most 50 seconds by default; `seconds` is 0-50, and 0 does not wait. A timeout is a successful state answer with a note to wait until `help-ended`, not a withdrawn request |
| `help.status` | `session` | `state` (`none`, `waiting`, `taken`, `given` or `withdrawn`), `request` (its number in this session), `reason`, `asked_by`, `holder`, `actions`, `note`. If a person has taken control without being asked, there is no `request`, `reason` or `asked_by` |
| `help.withdraw` | `session` | `state`. For agents, as long as nobody has taken control |
| `control.take` | `session` | As `help.status`. For people |
| `control.give` | `session` | `state`. For people |
| `blindfold.on` | `session` | `blindfold`: `true` |
| `blindfold.off` | `session` | `blindfold`: `false` |
| `command.list` | | `commands` |
| `caller.leave` | | Says that nothing more will come from the caller, for programs that call for others. T1000 does the same when a connection to this API ends. Sessions that only this agent has used close after 30 minutes without use |

These come with the recorder, which is a plugin and can be turned off. If the system does not have the FFmpeg
that it needs, there is only `recording.start`, which ends as `recording-off` and says what is missing.
[RECORDING.md](RECORDING.md) says what a recording has in it. A
`recording` is a text that names it, `step` a number from 1, and times are in seconds
from the start of the recording.

| Command | Parameters | Result |
|---|---|---|
| `recording.start` | `session`, `name`?, `video`?, `sound`?, `steps`?, `console`?, `network`? | `recording`, `folder` |
| `recording.stop` | `session` | `recording`, `folder`, `seconds`, `video` (names of files), `steps` (how many), `problems`; once all is written |
| `recording.list` | | `recordings`: a list of `recording`, `name`, `state` (`recording`, `finished` or `interrupted`), `session`, `started`, `seconds`, `has_steps`, `has_video`, `has_console`, `has_network` |
| `recording.steps` | `recording`, `first`?, `last`?, `text`?, `errors`? | `steps`, `summary`, and if there is more, `more_from`. A line of the `kind` `left-out` says how many `events` before a step were too many. A step has `notes` if there were errors, warnings, failed requests or dialogs in its pages, or `not listened to` if T1000 did not hear a tab then, and `before` tells of those before the first step |
| `recording.step` | `recording`, `step` | The step with its whole result, and `console` (`level`, `text`, `place`, `count`, `tab`, `at`), `requests` (as in `network.list`, with `tab` and `at`) and `dialogs` (`kind`, `text`, `origin`, `answer`, `entered`, `by`, or `unanswered`), and how many are missing: `console_left_out` and so on, and `lost`. `not_listened_to` has the `tab`, `at` and `until` of times in which T1000 did not hear a tab |
| `recording.search` | `recording`, `what`? (`console`, `request` or `dialog`), `text`?, `failed`?, `first`? | `found`: a list of these with `step` (0: before the first) and `what`; if there is more, `more_from`, for `first`, and `left_out` for what is missing of one step. `missing` says in sentences what the recording may not have |
| `recording.picture` | `recording`, `step`, `when`? (`before` or `after`) | `image` (`mime`, and `data` in base64) |
| `recording.compare` | `recording`, `with`? (another one), `first`?, `second`? (steps; both, or with `with` none) | For steps, `text`: lines that went (`-`) and came (`+`), and `picture_changed`. `new`: `console`, `requests` and `dialogs` that only the second has: errors, warnings and failed requests. If the first may have had them without knowing, they are in `cannot_tell`; `missing` says why, for both |
| `recording.delete` | `recording` | |

`session` and `tab` are handles: texts without further meaning. They are the same for
all clients, and stay valid when the client that opened them leaves. `tabs` is a list
of `tab`, `state`, `title`, `url` and `asked`. `url` is the address of the page that is there.
If `asked` is `true`, the tab is not there: somebody has asked for this address, and it is
still loading or has failed. An address from under a blindfold is left out for agents;
when that is over, they get the one the page has then.
A person also gets the `document`: the number of the page at the address, as in the
description of a live picture. It is left out while T1000 does not know it: after `tab.goto`, or
when the tab has just gone elsewhere. They get what the events have told before as well: `cursor`; and `crashed` (`true`) and
`load_error` (Chromium's number) if that is how the page is now. A
`state` is `starting`, `open` or `closing`.
If the page at `url` was loaded with a certificate that is not trusted but accepted, the tab
has `certificate`: `accepted`, and `certificate_by`: the `rule` that accepts it, or `by` and
`by_kind` of who did. That stays so as long as the page is there. `certificate_by` is left
out if it is not certain. What somebody has accepted under a blindfold, only people see. `refused_certificates` is a list of what the page wanted from other
sites and did not get: `scheme`, `host`, `port`, `address`, `fingerprint`, `problems`, `can_accept` and
`public_name_at_local_address`, as described under "Certificates".
A session is `protected` if it cannot write to the files of this machine. The texts of
`session.protection` describe in full how it is locked in and what is not covered.
A tab whose page waits for a login has `login`, with `login`, `origin`, `realm` and
`unencrypted` as in `login.needed`.
A tab that pretends something has `emulates`: the parameters of `tab.emulate`, and `by`,
who wanted it.

`popup` is a handle as well, from the event `popup.offered`. `download` and `picker` are
numbers in their session, from the events `download.started` and `filepicker.opened`.
The descriptions in `command.list` say more about each command.

All programs of a user see and use the same sessions. Close those you open: they do
not end with your connection.

## The mouse

A session has one mouse pointer. People and agents share it, and it goes along from tab to
tab, also through a blindfold. It moves from where it was to the new place, and the page sees
its whole way: what opens when the mouse passes by, opens. The first time it comes in at the
edge that is nearest. `pointer` of `session.open` says how it moves; without it, `input.pointer`
of the [configuration](CONFIGURATION.md) does, or else it is `direct`:

| | `direct` | `natural`, as a person's hand |
|---|---|---|
| Way | Straight, in even steps of about 10 pixels | A little bent, slow at the start and the end, with small corrections there |
| Time | At once. A click across a whole tab takes about 100 milliseconds more than one on the spot | Up to about one and a half seconds, longer to things that are far or small |
| Where it clicks on an element | In the middle | Somewhere near the middle |
| Before a click | | It rests for a moment |
| The button stays down | 40 to 90 milliseconds | 60 to 160, now and then up to 600 |

Some pages act when a button goes down and others when it goes up, so it always stays down for a
moment. The answer to a call that used the mouse has the lengths in `pauses_ms`, with those
between the clicks of a double-click and at both ends of a drag.

Everything that varies comes from the `seed` of the session: `session.open` tells it, and takes it.
**To run a failed test again just as it was, open the session with the `pointer` and the `seed` it
had.**

`page.move` only moves it, straight to a place or along a path: for maps, charts, drawings, and
menus that close when the mouse leaves them on its way.

`page.act` with `click` or `double-click` scrolls to an element, moves the mouse there and clicks. What is
under the mouse at that moment gets it, as for a person. If that is not the element, or it moves
away or goes before the button is up, `note` says what happened. With `press` it does not use the
mouse, so none of that can come between: take `press` to get on, and `click` to test what people
meet.

## Certificates

If the browser does not trust the certificate of a site, T1000 decides by the rules of its
[configuration](CONFIGURATION.md#sites-with-a-certificate-of-their-own). Nothing waits for an
answer: what no rule accepts is refused at once, and the load ends as `certificate-refused`
with these `details`:

| Field | Meaning |
|---|---|
| `scheme`, `host`, `port` | The site. The scheme is `https`, or `wss` for a WebSocket |
| `address` | The IP address its name led to. Empty if that is not known, as behind a proxy |
| `fingerprint` | The SHA-256 of its certificate, in hexadecimal digits |
| `problems` | A list of `unknown-issuer`, `other-name`, `out-of-date`, `revoked`, `weak`, `invalid`, `intercepted`, `not-pinned` and `other`. The browser does not look at the dates of one whose issuer it does not know |
| `can_accept` | `false` if nobody can accept it |
| `public_name_at_local_address` | `true` is a warning sign: somebody may have pointed a public name at this machine or the local network |
| `status` | Chromium's number for the error |

If two tabs were on their way to the same site, one of them may get only the `status`. Go
there again to get the rest.

`certificate.accept` accepts one that was refused in this session, for agents and people
alike. It counts for exactly this certificate at this scheme, host, port and address, for all
tabs, until the session ends. A name that leads to two addresses, like `localhost`, may have
to be accepted twice. Once a page has used it, the browser no longer asks, also not for the
other scheme at the same place. Nothing is remembered after that. What was refused under a blindfold, only
people can accept. So it is if a rule of the configuration names another certificate for the
site: the details then have `only_people`: `true`, and the event `can_accept`: `only-people`.
But if `can_accept` is `false`, for example because the address is not known, people cannot either.

T1000 does not hear if a site shows a trusted certificate later in the same session. The tab then
still says `accepted`.

## The text of a page

Each line is an element: its role, its name in quotes, its `ref`, its states in brackets, and
after a colon its value or text. What is in it stands below, two spaces further in. Lines that
would say nothing are left out:

- In a table without header cells, only what is in the cells is told. An empty cell stays if the
  row has several others. With header cells every cell is told, as its place has a meaning.
- A list or a row around one other element is told as that element.
- A `list` is not told if all in it are told as `listitem`, unless another list is right before it.

A link without a name has the end of its address: `- link [ref=e7] [to="vote"]`. The text of a
frame stands on a line of its own below `- iframe`.

References do not survive a different document, including going back or forward
to one seen before, or reloading. Without `read`, those commands say when old
references are gone. A stale reference distinguishes an element that disappeared
from a document change and a confirmed history move or reload. Read the page again.

## Reading after an action

Without `read`, an action says when T1000 knows that the tab is loading another
page: `The tab is loading another page. Use wait with until "loaded", then page.read.` Existing notes
about the action stay. This is a loading hint, not a promise about the result.

An action with `read` answers once the page has not changed for 0.3 seconds. If the action has
made the page ask a server for a document, a script, a style or data, it waits for the answers,
and on a large page that never stands still for a description that is newer than the action. That
takes at most 3 seconds, or 5 if the page is loading. For what takes longer, use `wait`.

## Reading a page again

Whoever reads a page for the first time gets its start. After that, `page.read` and every
command with `read` tell the same caller only what has changed since they last read it. The
result then has `changes`: `true`, and the `text` looks like this:

```
Page: "Shop"
Tab: t-0123, viewport 1280x800

Changed since you last read it: 3 of 41 lines (+ new, ~ changed, x gone). Read the page with "full" to get all of it.
  ... 12 lines as before
  - list
  ... 2 lines as before
x   - link "Green tea" [ref=e7]
+   - link "Black tea" [ref=e41]
  ... 20 lines as before
~ - button "Pay" [ref=e9] [disabled]
  ... 4 lines as before
```

| Start of the line | Meaning |
|---|---|
| `+ ` | A new line |
| `~ ` | A line about an element that was there before, as it is now |
| `x ` | A line that is gone. If its element is somewhere else now, it ends with `(moved)` |
| `x ... 12 lines with e8 to e18` | Between two such lines: more that are gone, and the references in them |
| `  ... 12 lines as before` | They have not changed |
| Two spaces and a dash | Not changed either: an element that has a change inside |

Lines of the page have a dash after the mark, so a page cannot write such lines itself. Go
through the lines you have from the top, and you have the page as it is now.

`full`: `true` asks for the whole page, for example when an agent no longer has it. You also get
all of it, without `changes`:

- if the tab shows another page, or loaded the same one again,
- if more than half of it has changed, or the changes would be longer than the page,
- if `characters` is larger than the limit that has cut it before,
- if the last answer did not reach you, or if four others have read the page since.

A cut answer has a separate `read_on` string with the number of remaining lines
and a `page.read({tab, from})` example. Up to 20 headings of the rest, with refs
and line numbers, stay in `text`. The MCP adapter translates only `read_on` to
tool names such as `page_read` and appends it after the page; it never translates
the page's own words, including heading labels. Protocol clients get dotted
command names in the separate hint.

`from` is a one-based line in this caller's last reading of the whole page, not a line
in the formatted answer. It continues with whole lines; a single long first line
may exceed `characters` so that reading on cannot get stuck. Unread lines are
never counted as "as before". If the page has changed, those changes come first,
and the requested line is found in the new page. If the previous reading is lost,
or the page cannot be matched, the answer explicitly restarts at the top.
Use `from` only for a whole-page reading, without `full`, `ref`, `interactive` or
`depth`. A `ref` reads just that element; the line number of a heading reads on
through its section.

A reading with `ref`, `interactive` or `depth` is always complete and changes nothing about this.
Agents that share an MCP connection are one caller, and so are those that connect over HTTP with
the same client name.

## Dialogs

A page that opens a dialog stands still until somebody answers it, however long that takes. All
calls that are at work in its tab end at once: those that act, like `page.click` or `tab.goto`,
with the `dialog` in their result, all others with the error `dialog-open` and the dialog as
`details`. So does every later call that names the tab, but not `dialog.answer`, `tab.close`, and
`wait` for an event about dialogs or for a person. `session.list` has the `dialog` with its tab
until somebody has answered it.

| Field | Meaning |
|---|---|
| `dialog` | Its handle. Give it to `dialog.answer`, so that you do not answer another one than you have seen |
| `kind` | `alert`, `confirm`, `prompt`, or `leave` if the page asks whether to leave it or load it again |
| `text` | What the page says. Show it as plain text, together with the `origin`. Empty for `leave` |
| `origin` | Of the page or frame that asks |
| `suggestion` | What a prompt has in its field |

`accept` is the yes or no. A prompt gets the `text`, or without it what the page suggests.
`dialog.answer` returns when the page has dealt with the answer. What the call that led to the
dialog would have returned is lost, also the `note` on what a click has hit: look at the page. The
mouse stops there, without the rest of its way or the second click, and a button or key that is down
goes up after the answer. Clicks and keys of a person fail as `dialog-open`, too, also those that
were on their way when it opened, so show the dialog instead of the page. An `input.failed` tells of
them, but not of a `move`.

`tab.close` asks a page that somebody has used, like a browser does. If the page has something
against it, the result has `still_open`: `true`, and the tab closes with a yes to its dialog. A second
`tab.close` always closes it, also while T1000 still waits for the page. If the browser has not
closed the tab after 10 seconds, the result has `still_open`: `true` and a `note` instead. A page
that has crashed is not asked, and one that hangs has half a second. `session.close` never asks.

A dialog that was opened under a blindfold is for people, also after it. Agents get `dialog-open`
without details then, and `tab.close` only `still_open`: a person has to answer, or the agent calls
`tab.close` once more. While a blindfold is on, a dialog from before it is not told either.

`t1000 check --url` answers by itself: OK to an `alert`, Cancel to a `confirm` or `prompt`.

## Control and the blindfold

One side at a time has control of a session, and only that one acts. At first the agents have
it. A person takes it with `control.take`, also without having been asked, and gives it back
with `control.give`. Everybody can look all the time.

- **While a person has control**, agents get the error `not-in-control` when they act. What an
  agent has begun ends first; what still waits does not begin. `wait` with `until`
  `help-ended` ends when control is theirs again, and `help.status` says then what the person did.
- **Without control a person only watches.** Clicks, keys and scrolling, answers to dialogs and
  logins, the blindfold, and all other commands with the `page_use` `act` end as
  `not-in-control`. One person at a time has control; the others get `taken-by-other`.
- **An agent asks** a person to take control with `help.ask`, and waits from then on. It can
  withdraw that until somebody has taken control. If a person has control already, the
  request tells them what the agent needs.

`help.ask` waits by itself for up to 50 seconds and returns `given` when the person
is done. If nobody has given control back, it says so; keep waiting with `wait`
until `help-ended`. `seconds`: 0 returns immediately. A cancelled call stops only
its wait, not the request. For private input, use `private`: `true`: validation
finishes before anything changes, and the blindfold is on before `help.asked`
can be shown. A refused request leaves no new request or blindfold.

A person needs control to turn the blindfold on or off, and it ends when they give control.

While a session has a blindfold, agents get nothing of its pages, and nothing of that time
afterwards. Commands that show something end as `blindfolded`; those that do something
answer only with `not_told`. People see everything all the time.

What a page tells is some milliseconds old when it arrives. So when a blindfold ends, T1000
has the page described and drawn anew. Until that is there, mostly for some hundredths of a
second, agents do not hear what the page tells, `session.list` has no `title` for them, and
their calls that read or use the page wait.

**A blindfold clears the history of all tabs in its session.** Otherwise an agent, or a page
itself, could go back to what a tab showed under it. Only the page that is open when the
blindfold ends stays. So there is no way back or forward from it: `tab.back` ends as
`no-such-page`, also for people. Use `tab.goto`. A page that a person has asked for and that
arrives later comes on top of it. T1000 has the browser confirm that the history is gone.
Until then agents can do nothing in the tab, and after 5 seconds their calls end as
`private-history`. They can open another tab.

If the client that has control leaves, the agents have control again. If they had asked for
help, the request is open again instead. A blindfold stays in both cases, until somebody takes
control and gives it. The keys and buttons that the client held are released.

## Events

```json
{"jsonrpc": "2.0", "id": 2, "method": "events.subscribe",
 "params": {"prefixes": ["session.", "tab."]}}
```

From then on the connection gets every event whose name starts with one of the
prefixes. `""` stands for all events. Each `events.subscribe` replaces the one before,
so an empty list ends the events. The result is `{}`. Without `events.subscribe` a
connection gets no events.

| Event | `data` |
|---|---|
| `session.opened` | `session`, `name` |
| `session.ended` | `session`, `reason` (`closed`, `idle`, `shutdown` or `failed`), `engine_reason`. Its tabs end with it, without events of their own |
| `tab.opened` | `session`, `tab` |
| `tab.address` | `session`, `tab`, `url`, `asked`: as in `session.list`. Comes when somebody asks for an address, when the page is there, and when a link or a script has led it elsewhere. With `certificate` and `certificate_by` as there. For people it also has the `document` once that is known, and comes again when that is new: only without one, `asked` means that somebody has just asked |
| `tab.title` | `session`, `tab`, `title` |
| `tab.ended` | `session`, `tab`, `reason`, `engine_reason` |
| `tab.crashed` | `session`, `tab`. The tab can go to a new URL |
| `tab.cursor` | `session`, `tab`, `cursor`: a CSS name like `pointer`, or `custom` |
| `page.loaded`, `page.failed` | `session`, `tab`, and `status` (HTTP, or 0 if there is none) or `error` (Chromium's number) |
| `certificate.accepted` | `session`, `tab` (not for a call), `scheme`, `host`, `port`, `address`, `fingerprint`, `problems` (as one text), and the `rule` that accepts it, or `by` and `by_kind`. Once in a session for each of them |
| `certificate.refused` | `session`, `tab`, `scheme`, `host`, `port`, `address`, `fingerprint`, `problems`, `for` (`page` or `resource`), `can_accept` (`yes`, `no` or `only-people`), and `warning` for a public name at a local address |
| `popup.offered`, `popup.ended` | `session`, `tab`, `popup`; the first also `url` |
| `download.started`, `download.ended` | `session`, `tab`, `download`, `name`, `type`; the second also `state`, `size`, `reason` |
| `filepicker.opened`, `filepicker.ended` | `session`, `tab`, `picker`; the first also `kind` and `accept`, the second `state` |
| `dialog.opened` | `session`, `tab`, `dialog`, `kind`, `text`, `origin`, and for a prompt `suggestion`: as under "Dialogs". Texts are cut after 2000 bytes |
| `dialog.answered` | The same, once it is over and the page goes on, and `answer` (as for `dialog.answer`), `by`, `by_kind`, and for a prompt that was accepted, `entered` |
| `dialog.ended` | As `dialog.opened`. Nobody has answered: the page went away |
| `clipboard.*` | `session`, `tab`, and what a page did: `written`, `refused`, `read` or `allowed` |
| `input.*` | `session`, `tab`, `by`, `by_kind`, and what a person did: the parameters of `page.act` and the like, or see "A person's input" |
| `login.needed` | `session`, `tab`, `login`, `origin`, `realm`, `unencrypted`?: a server wants a user name and a password by HTTP before it shows the page. Until then the tab only has an error page of the browser. T1000 has loaded the page a second time to learn who that is. `realm` is what the server calls the place, shortened if that is long. `unencrypted` is `true` if others in the network can read what is sent there |
| `login.ended` | `session`, `tab`, `login`: nobody can answer that one any more, because the tab has the page or goes elsewhere |
| `input.login` | `session`, `tab`, `by`, `by_kind`, `origin`: a person has logged in there with `login.answer`: the browser has given it to the server, and that has shown the page. Without the user name and the password |
| `control.*`, `help.*`, `blindfold.*` | `session`, `by`, `by_kind`, and the number of the `request` if there is one: `help.asked` (with `reason`), `help.withdrawn`, `control.taken`, `control.given`, `control.left` (the client has gone), `blindfold.on`, `blindfold.off` |
| `call.started` | `call` (a number), `plugin`, `caller` (`label` and `kind`), `command`, `parameters`, `page_use` (`none`, `filter`, `see` or `act`: what the command has to do with a page) if there is such a command, and `session` if the parameters name one |
| `call.finished` | `call`, `duration_ms`, and `result` or `error` (`code`, `message`, `details`). Agents get `"hidden": true` instead of `parameters`, `result` and `error` in both if a blindfold hides them |
| `caller.gone` | `label`, `kind`. A connection to this API has ended, or an MCP client that was connected with `t1000-mcp-stdio` |
| `events.dropped` | `count`. See "Read all the time" |

Plugins can add events, which start with the plugin's name. The `call.` events tell of
all calls, whoever makes them. For calls through this API, `plugin` is `api`, and
`label` is the `caller` of the `hello`.

Most events also have a `number`, which counts the events of their session. While a
session has a blindfold, only clients of the kind `person` get the events about its
pages; these have no `number`. Agents get what is left.

What a session keeps from under a blindfold stays hidden from agents when that is over:
addresses, downloads, file pickers and popups. An event about a call by a person who gets
such a thing has `hidden` instead of the result for them. The clipboard is emptied when the
blindfold ends, if its content was copied under it. A copy that is still under way when a
blindfold begins or ends is lost. A person who still needs the text copies it again.

While the blindfold is on, a page gets such content only for a person: the last input of
its tab must be a person's, and no agent may have acted on the tab since the copy began.
To all other pages the clipboard is empty. A person who wants to paste there copies it
again. An agent can still paste what it has written itself with `clipboard.write`.

T1000 believes a client that says it is a person. So do not give the API's token, or
the account that T1000 runs as, to an agent that must not see what a blindfold hides.

For an agent, the result of a call with a `session`, `tab` or `popup` can also have
`events`, a list of what happened in the session since its last call, each with `event`
and `number`. In an error it is `data.events`. The result of a call with a `tab` can also
have `url`: where the tab is now, if this agent does not know yet. That is so when a
server, a link, a script or somebody else has led it there.

Events and answers come in the order in which T1000 learned of them. The
`call.finished` of a call comes before its answer.

## Live pictures

A client can watch a tab. This is made for programs that show it to a person.

```json
{"jsonrpc": "2.0", "id": 3, "method": "pictures.subscribe",
 "params": {"tab": "t-1", "formats": ["webp", "jpeg"], "max_width": 1280, "rate": 30}}
```

| Parameter | Meaning |
|---|---|
| `tab` | The tab to watch |
| `formats`? | What the client can take, the best first. T1000 uses the first one that it has for this connection. Without it: `bgra` on the Unix socket and `jpeg` on the WebSocket |
| `max_width`?, `max_height`? | T1000 makes larger pictures smaller, in proportion, before it sends them. In pixels |
| `rate`? | The most pictures in a second, 1 to 60. Without it: 30 |

| Format | Where | What it is |
|---|---|---|
| `bgra` | Unix socket | Pixels without compression: 4 bytes each, blue, green, red and alpha, the rows from the top without space between them. The colors are already multiplied by alpha |
| `jpeg` | Both | A JPEG file. Transparent pages lie on white |
| `webp` | Both, if this T1000 was built with it | A WebP file, smaller but slower to make |

The result has the `subscription`, a number to use in what follows, and the `format`. If
T1000 has none of the formats, the error is `no-format`, and `details.formats` has those it
has.

The first picture comes at once, also of a page that does not change. A tab that has not
shown any page yet sends its first picture when it does. An open drop-down list is part of
the picture.

### Get the next one

T1000 sends one picture and then waits until the client asks for another:

```json
{"jsonrpc": "2.0", "method": "pictures.next", "params": {"subscription": 1}}
```

The next picture comes when the tab shows something new, and is the newest there is then.
What came between is skipped. So a slow client gets fewer pictures, never old ones. Each
`pictures.next` stands for one picture. Over a long distance, ask for two or three
at the start, so that the next one is already on its way while you draw.

`pictures.change`, with the `subscription`, `max_width`? and `max_height`?, sets new limits,
for example when a window has another size. Without a number there is none. The picture
that was sent last then counts as new, so the next one comes also if the page is still.

`pictures.unsubscribe`, with the `subscription`, ends it. So does the end of the connection.

`pictures.next`, `pictures.change`, `pictures.unsubscribe` and, below, `pictures.release`
have nothing to say in an answer, so leave out the `id`. With an `id` the
result is `{}`.

### On the WebSocket

Each picture is one binary frame. The only other binary frames are live sound, if you have
subscribed to it; the `subscription` says which is which.

| Bytes | Content |
|---|---|
| 4 | The length of the description, an unsigned number, most significant byte first |
| That many | The description, JSON in UTF-8 |
| The rest | The picture |

### On the Unix socket

Each picture is a message like an event, and its pixels or its file are in shared memory:

```json
{"jsonrpc": "2.0", "method": "picture",
 "params": {"subscription": 1, "picture": 5, "format": "bgra", "size": 4096000,
            "width": 1280, "height": 800, "page_width": 1280, "page_height": 800,
            "time_us": 81234567}}
```

A file descriptor comes with the first byte of this message (with its length, that is), as
`SCM_RIGHTS`. Read with `recvmsg` all the time, put the descriptors you get into a queue,
and take the oldest for each `picture`. It is a sealed memfd with `size` bytes, which nobody
can change any more: map it for reading, and close it when you are done.

Then say so. At most 3 pictures can be with a client; T1000 sends no more until one is back:

```json
{"jsonrpc": "2.0", "method": "pictures.release", "params": {"subscription": 1, "picture": 5}}
```

This also works after the subscription has ended.

### The description

| Field | Meaning |
|---|---|
| `subscription` | The number from the result of `pictures.subscribe` |
| `picture` | The number of the picture, from 1 in each subscription |
| `document` | For people: the number of the page it shows. If it is not that of the tab's address in `session.list` or `tab.address`, the page may be at another one: tell the person before they type something private |
| `format` | As above |
| `size` | How many bytes the picture has |
| `time_us` | When the tab showed it, in microseconds on the clock of its session. Live sound has the same clock |
| `width`, `height` | Of the picture, in pixels |
| `page_width`, `page_height` | Of what the tab shows, in CSS pixels |

Two messages tell what else happens to a subscription:

| `method` | `params` | When |
|---|---|---|
| `pictures.resized` | `subscription`, `width`, `height`, `page_width`, `page_height` | Before the first picture, and before each one with another size |
| `pictures.ended` | `subscription` | The tab is gone. Nothing more comes |

While a session has a blindfold, people go on seeing. For agents, `pictures.subscribe` ends as
`blindfolded`, and those who watch already get no pictures until it is over. The first
one after that was also drawn after that, and T1000 has the page drawn anew for it. The same
holds for `page.screenshot`.

A session does not end for lack of use while somebody watches one of its tabs.

## Live sound

A client can also listen to a tab. T1000 itself never plays anything.

```json
{"jsonrpc": "2.0", "id": 4, "method": "sound.subscribe", "params": {"tab": "t-1"}}
```

The result has the `subscription`, a number that no subscription to pictures has. From then
on the sound comes by itself, in pieces of about 40 ms on the WebSocket and 10 ms on the Unix
socket, or less at the end of a sound. While the tab plays nothing, nothing comes.

`sound.unsubscribe`, with the `subscription`, ends it. So does the end of the connection.

On the WebSocket, each piece is one binary frame, made like that of a picture: the length of
the description, the description, and then the samples. On the Unix socket it is a message,
with the samples in Base64 as `samples`:

```json
{"jsonrpc": "2.0", "method": "sound",
 "params": {"subscription": 2, "sound": 7, "time_us": 81240000, "rate": 48000,
            "channels": 2, "frames": 480, "missing": 0, "samples": "AAD//w..."}}
```

| Field | Meaning |
|---|---|
| `subscription` | The number from the result of `sound.subscribe` |
| `sound` | The number of the piece, from 1 in each subscription |
| `time_us` | When the tab played the first sample, on the same clock as the `time_us` of a picture |
| `rate` | Samples in a second, in each channel |
| `channels` | How many there are |
| `frames` | How many samples each channel has in this piece |
| `missing` | How many samples of each channel T1000 has left out right before this piece, because the client did not take them. Usually 0 |

A sample is a signed 16-bit number from -32767 to 32767, the low byte first. The first ones
of all channels come first, then the second ones, and so on.

Play the pieces one after the other, and wait for about 0.1 seconds before the first one, as
some take longer to arrive than others. If `time_us` is later than the end of the piece
before, the tab was silent in between, or a piece got lost: on a busy machine the browser
itself leaves out some 10 ms now and then, and `missing` does not count those. T1000 keeps at most half a
second for a client that does not take it, and then leaves out the oldest. What is already on
its way through the network does not count, so leave out what comes too late to be played.

When the tab is gone, the message `sound.ended` comes with the `subscription`, and then
nothing more.

While a session has a blindfold, people go on hearing. For agents, `sound.subscribe` ends as
`blindfolded`, and those who listen already get nothing until 0.2 seconds after its end,
because pages make sound ahead.

A session does not end for lack of use while somebody listens to one of its tabs.

## A person's input

These messages pass on what a person does with a mouse and a keyboard, so only clients of
the kind `person` can send them. Agents get `only-people`: they have `page.act`,
`page.click`, `page.type` and the other commands of `page.`. The messages are meant for
the tab the person is looking at, so all of them have its `subscription`. Leave out the
`id`: a moving mouse then costs one short message for each step, and nothing comes back.

| Method | Parameters besides `subscription` |
|---|---|
| `input.pointer` | `action` (`move`, `down` or `up`), `picture`, `x`, `y`, `button`? (`left`, `middle` or `right`), `clicks`? |
| `input.wheel` | `picture`, `x`, `y`, `right`?, `down`? |
| `input.key` | `action` (`down` or `up`), `key`, `code` |
| `input.text` | `text` |
| `input.paste` | `text` |

- **Positions** are in pixels of the picture that the person saw, from its upper left corner,
  and `picture` is its number. If the tab has gone to another page since that picture, the
  input fails with `page-changed`: nobody clicks on something they have not seen. T1000 finds the place on the page, whatever size the picture
  had. Fractions are fine. `right` and `down` say how far the wheel moves the page, in the
  same pixels; less than 0 is left and up.
- **Clicks:** send `down` and `up`. `clicks` is 2 for the second click of a double-click and 3
  for the third of three, for `down` and for `up`. Without it: 1.
- **Keys** have the names that browsers use: `key` and `code` of a `KeyboardEvent`, so a web
  page can pass on what it gets. Send `down` again while a key repeats. The `key` counts for
  what is typed, so every keyboard layout works; `code` says which key it was.
  Keys that T1000 does not know are ignored.
- **Text** goes in where the cursor is, at once and in any script. Use it for what an input
  method or a phone's keyboard has composed, and leave out keys with the names `Process`,
  `Dead` and `Unidentified`.
- **Paste** puts the text into the clipboard of the session and presses Control+v there. Do not
  send the keys of the person's own Control+v as well.

Everything arrives in the order in which it was sent, also with commands like `control.give`
in between, and nothing of an agent gets into the middle of it. If the page is slow, moves and
turns of the wheel that still wait are put together. Clicks, keys and text never are.
After an `input.paste`, such a command and another paste wait until the page has the text,
a quarter of a second as a rule, and 2 seconds if the page does not want it.

What is held when the client leaves or the subscription ends is let go of; input that was sent
before `pictures.unsubscribe` still arrives. If the client leaves, what still waits is dropped,
also commands that wait behind input: it counts as leaving
then, and a blindfold stays. If your window loses
the keyboard, send `up` for the keys that are down.

If something could not be passed on, this comes, because there is no answer that could say so:

```json
{"jsonrpc": "2.0", "method": "input.failed",
 "params": {"subscription": 1, "code": "no-answer", "message": "The page is too busy to take input. ...",
            "lost": 4}}
```

It also comes if the `subscription` is over, for example because the tab has just closed: a
click that nobody hears of could be the one that mattered. If the page or the tab is gone, or a
dialog is open, you do not hear of a `move`, nor of a key that went `up`: it did its work when it went down, and
often that is why the page is gone. Only Space counts, because it presses buttons on its way up.
The code is `unknown-subscription` then, and it is about this one message only.
A message with wrong parameters is not told about in this way. While you write a client,
send an `id`: then you get an answer, once the browser has taken the input.

What still waited is then dropped too, and held keys and buttons are let go of: `lost` is how
many messages that were. With the code `page-changed` it is only this one that is lost: the
input behind it goes on to the new page, and what is held stays down, unless it was the
release of a key or a button that was lost. The codes are those of `page.click` below, and
`blindfold-changed`: somebody else turned a blindfold on or off after T1000 got the input and
before the page did. It was meant for the time before that, so it goes nowhere. Your own
`blindfold.on` and `blindfold.off` keep their place among your input, and end nothing.

`control.give` and `blindfold.off` let agents see the page again, so they need the input
before them: if some of it fails while they wait for it, they are not carried out either,
and have the same `code` in their error. Look at the page, and call them again.

The agent can see what a person did, unless there is a blindfold: as the events
`input.click`, `input.drag`, `input.scroll`, `input.type`, `input.press` and `input.paste`. Typed
letters come together as one text, and the steps of a moving mouse are left out.

## A viewer, step by step

1. Connect, and say `hello` with the `kind` `person`.
2. `events.subscribe` with `session.`, `tab.`, `page.`, `help.`, `control.` and `blindfold.`, then
   `session.list`. Events that came in between may tell what the list has already.
3. Show the sessions by `name`, with the `title` and `url` of their tabs. A `control` in the
   list whose `state` is `waiting`, or the event `help.asked`, says where somebody is wanted, and why.
4. `pictures.subscribe` for the tab the person chooses, and draw what comes. `sound.subscribe`
   if they want to hear it.
5. `control.take`, whenever the person wants to, asked or not. Now the agent waits. Pass on what
   the person does as `input.`, and nothing before that: without control all of it fails.
6. `blindfold.on` hides the session from agents while the person types something private.
7. `control.give`. This also ends the blindfold.

[examples/t1000_client.py](examples/t1000_client.py) can take pictures on the Unix socket.

## Read all the time

T1000 never waits for a client, so read even when you expect nothing.

- **Pictures** wait for you: see "Live pictures".
- **Events:** if more than 1000 wait for a client, the oldest go. An `events.dropped`
  comes in their place and says how many went. You get it whatever your prefixes are.
- **Answers** are never dropped while the connection lasts. If 64 MiB or more already wait for a client when the
  next message comes, T1000 closes the connection and writes the reason to its log.

## Errors

| Field of `error` | Meaning |
|---|---|
| `message` | What is wrong and what to do about it, for a person or an agent |
| `data.code` | A short word that does not change. Programs should look at this |
| `data.details` | More about it, if there is more |
| `code` | A number, as JSON-RPC asks for it |

| `code` | `data.code` | Meaning |
|---|---|---|
| -32700 | `not-json` | The message is not one JSON value in UTF-8 |
| -32600 | `bad-message` | It is JSON, but not a request as described here |
| -32601 | `unknown-command` | There is no such method |
| -32602 | `bad-parameters` | `details.field` names the parameter, if it is one |
| -32000 | Any other | See below |

The `id` is `null` if T1000 cannot tell which request it is about.

| `data.code` | Meaning | Afterwards |
|---|---|---|
| `hello-first` | The first message is not a `hello` | Closed |
| `unsupported-version` | T1000 speaks none of the client's versions. `details.versions` has its own | Closed |
| `wrong-user` | The client belongs to another user (Unix socket) | Closed |
| `wrong-token` | The `hello` does not have the right token (WebSocket) | Closed |
| `too-long` | The message is longer than allowed (Unix socket; the WebSocket has close code 1009) | Closed |
| `shutting-down` | T1000 is about to end | Closed soon |

"Closed" means that T1000 closes the connection after this answer. It also does so
after any other error in the first message. It does not wait for you: if sending fails,
read what is still there, which says why. Calls that are still running then go on, but
their answers go nowhere. After all other errors the connection goes on.

Commands have more codes. Those of the commands above:

| Command | Codes |
|---|---|
| All with `session`, `tab` or `popup` | `unknown-session`, `unknown-tab`, `unknown-popup`, `not-ready`, `closed`, `session-ended`, `blindfolded`, `blindfold-changed`, `not-in-control`, `private-history`, with a `tab` `dialog-open`, and `no-answer` if it needs to know what the page is like now and the page does not say |
| `session.open` | `too-many-sessions`, `start-rejected`, `guests-unsupported`, `protection-refused`, `wrong-alloy-build`, `session-failed`, `closed` |
| `tab.open`, `popup.accept` | `tab-failed` |
| All with `ref` | `unknown-reference`, `stale-reference`, `not-in-view` |
| `page.act` and what follows it above | `unsupported`, `unknown-option`, `not-on-screen`, `bad-input`, `no-page`, `page-changed`, `refused`, `no-answer` |
| `tab.emulate` | `bad-parameters`, `refused` |
| `page.run` | `script-failed` (`details` has `line` and `column` in the script, and `stack`), `not-json`, `timeout`, `page-stuck`, `page-changed`, `no-page`, `private-page`, `out-of-reach`, `refused` |
| `page.measure` | `private-page`, `no-answer` |
| `element.read` | `private-page`, `out-of-reach`, `no-answer` |
| `network.read` | `unknown-request`, `not-complete`, `no-body`, `too-large`, `no-answer` |
| `page.screenshot` | `no-picture`, `picture-failed` |
| `sound.*` | `unknown-subscription` |
| `pictures.*`, `input.*` | `only-people`, `dialog-open`, `blindfold-changed`, `no-format`, `unknown-subscription`, `no-answer`, `no-page`, `page-changed`, `refused` |
| `wait` | `timeout` |
| `download.read`, `download.remove` | `unknown-download`, `not-complete` |
| `files.answer`, `files.refuse` | `unknown-picker`, `no-files`, `too-many-files`, `bad-name`, `same-name`, `several-folders`, `too-deep` |
| `clipboard.write` | `too-large` |
| `help.*`, `control.*`, `blindfold.*` | `already-asked`, `no-help-request`, `taken-by-other`, `not-in-control`, `set-by-person`, `only-agents`, `only-people` |
| `certificate.accept` | `unknown-certificate`, `cannot-accept`, `only-people` |
| `dialog.answer` | `no-dialog`, `other-dialog`, `dialog-open` |
| `tab.goto` | `certificate-refused`, `network-error` (`details.status` is Chromium's number), `login-needed` (`details` as in `login.needed`; without them if the tab has gone on before T1000 knew), `aborted`, `crashed`, `superseded`, `stopped`, `url-rejected` |
| `tab.back`, `tab.forward`, `tab.reload` | As `tab.goto`, and `no-such-page` |
| `login.answer` | As `tab.goto`, and `no-login`, `login-changed` and `wrong-login` (`details` as in `login.needed`, about the one that the tab waits for now; with `login-changed` also `sent`: whether the server got the answer), `login-running`, `login-interrupted` (`details.sent`), `refused`. If the tab goes elsewhere meanwhile, that ends it with `login-interrupted` |
| `tab.stop` | `no-answer` |

## The end

- If a client leaves, what its calls have set in motion goes on, and the answers go
  nowhere. Input that waits, and calls behind it, are dropped.
- If T1000 stops, all open calls end with `shutting-down`, and then T1000 closes the
  connections. Requests it has not read by then get no answer. The sessions are gone. Connect again once T1000 runs.
