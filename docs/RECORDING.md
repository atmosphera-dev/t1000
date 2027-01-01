# Record a session

T1000 can record what happens in a session: a video with sound for people, and a
history of all steps with pictures, errors and requests, in which an agent finds things
again.

## For agents

1. `recording_start` with the `session`. Nothing else is needed; a `name` helps to
   find it later.
2. Work as always.
3. `recording_stop` with the `session`. It answers once all is written, with the
   `recording`, its `folder` and how many steps there are.

Closing the session ends its recording as well. A session has one recording at a time,
and may have several one after the other. To leave something out, pass `false` for
`video`, `sound`, `steps`, `console` or `network`. The last two are a part of the steps, so
there are none without them.

Look at a recording with these, also while it is still running:

| Tool | Gives |
|---|---|
| `recording_steps` | What was called, with what, on which page, and what happened in between. At most 100 lines; `more_from` says where to go on. `text` finds steps by what is in them, `errors` those that failed. The `notes` of a step say what went wrong in the page, like `2 errors, 1 failed request, 1 dialog`; `before` says it for the time before the first step. `not listened to` means that T1000 did not hear a tab then, so nobody knows |
| `recording_step` | One step with its whole result, and the `console`, `requests` and `dialogs` that belong to it. `not_listened_to` says when T1000 did not hear a tab |
| `recording_search` | Messages of the console, requests and dialogs, each with its step: those with a `text`, only `failed` ones, or only `what` you name: `console`, `request` or `dialog` |
| `recording_picture` | What the tab showed `before` or `after` a step |
| `recording_compare` | What is different between the results of two steps, whether the picture is, and in `new`, which errors, warnings, failed requests and dialogs only the second one has. With another recording as `with`, `second` is a step of that one; without steps, it compares the whole recordings. If the first may lack something, because it was recorded without the console or requests, T1000 did not hear a tab, or there was a blindfold, then what only the second has is in `cannot_tell` instead of `new`. `missing` says why, for both |
| `recording_list`, `recording_delete` | All recordings, and an end to one |

Times are in seconds from the start of the recording. The `video` of a step says in
which file, and where in it, the step starts. Its `page` is where the tab was after it, also if a
link or `tab_back` led there. It is missing while the tab is on its way.

**A run has failed?** Read `recording_steps` and look for `notes`, then `recording_step` for that
step. If the same run worked before, `recording_compare` with both recordings shows what is new.

## What is in it

- **Video**: VP9 and Opus in WebM, which browsers and players show. It follows the tab
  that was acted in or opened last. If that one closes, it goes on with the one used
  before. When the tab has another size, the next file begins:
  `video-2.webm` after `video-1.webm`.
- **Sound**: what the page in that tab plays. T1000 never plays it on your machine.
- **Steps**: every call that names the session or one of its tabs, whoever made it. Those
  that do something to a page have a picture from before, and one from when the page has
  drawn something and then not changed for 0.3 seconds, at the latest after 2 seconds. If the next step comes
  sooner, the picture is from just before it, and may not show the effect yet. One that was
  still running when the recording ended, like the call that closed the session, has no result
  and is `unfinished`. If the page opened a dialog, it is in the result of the step that led to it,
  and the answer is a step of its own.
- **Console, requests and dialogs** of all tabs in the session. Each belongs to the step during or
  after which it came, by its own time: until the next step begins, whoever that is by. Requests
  count from when they began. There are errors and
  messages with their `place` in the page's code, and requests with method, address, status, kind, size, time
  and the reason if they failed. T1000
  does not add the headers and the content of requests. But the results of steps are there as they are:
  if you read a request with `network_read`, what you got is in that step.
- **Events** between the steps, like a loaded page, a download or a popup.

The request size is `transferred`: bytes over the connection, not the decoded body's
size, as in `network_list` and `network_read`. `recording_step` and `recording_search`
keep that key. Recordings made before the rename keep `bytes` as stored, including
recorded call answers. T1000 does not rewrite or migrate old recordings.

Pictures and files that are part of a call are left out of the history, as they are
large. Of each step there are at most 100 errors and warnings, 100 other messages, 100 failed requests
and 200 others, and 20,000 in a recording. Equal messages are there once, with a `count`. Where
there was more, `console_left_out` and `requests_left_out` say how much, and `lost` counts what came too
fast for T1000. If something else is missing, because the machine was too slow or a disk was
full, a `gap` in the history or `problems` in the result of `recording_stop` says so.

## What is not in it

T1000 cannot always hear a page: the browser may refuse, and after a single message of more than
64 MiB it says nothing more until the next page. Then the steps are `not listened to`, from the last
thing that T1000 heard on, and
`recording_stop` names tab and time in its `problems`.

While a session has a blindfold, **nothing** is recorded: no picture, no sound, no step,
no event, and nothing that a page says or loads. The video says "Not recorded" for that time, and the history has `paused`
and `resumed`. A step that was running when the blindfold came on is there without its
result, as `withheld`.

A request that was under way when the blindfold came on is not there either, unless it had
failed before.

The same goes for what the session has kept from that time, such as a download: if a
person looks at it later, that step is `withheld`, too.

Sound starts again 0.2 seconds after the pictures, because pages make it ahead.

What is still on the page when the blindfold comes off is recorded again, like
everything an agent can see. So before that, leave the page or clear what must stay
secret.

Everything else is recorded **as it is**. That includes passwords and other private
things that are typed or shown without a blindfold. Turn it on first.

## What it costs

To hear the console and the requests, T1000 turns on the browser's developer tools in every tab
of the session, and they stay on until the tab closes. Most pages do not get slower by that. One
that writes a lot does: with 20,000 messages in one go, a page was done after 2 seconds instead
of 0.4. If you record such a page, or want to know how fast a page is, start with
`"console": false` and `"network": false`. Only both together keep the tools off. A slow disk does not slow down the pages.

## The files

Recordings are in `~/.local/share/t1000/recordings`, or in `$XDG_DATA_HOME/t1000/recordings`
if that is set. Only you can read them. Each has a folder of its own, named after the
time, its name and a random part:

| File | Has |
|---|---|
| `recording.json` | When, which session, which files |
| `video-1.webm`, ... | The video |
| `steps.jsonl` | The history, one JSON object on each line |
| `pictures/` | The pictures, as PNG. Equal ones are there once |
| `results/` | Results that are too large for a line |

They stay until somebody deletes them, with `recording_delete` or by removing the
folder. A recording that T1000 could not end, because it crashed or the machine went
down, is `interrupted`: what it has until then can be used.

## Configuration

```jsonc
{
  "recorder": {
    "enabled": true,             // false: no commands for recording
    "folder": "/srv/recordings"  // Else as above
  }
}
```

T1000 can only record with the version of FFmpeg that it was built with. If that is not there, T1000 says so
when it starts, like "recording is off: libavformat.so.63 is not there", and `t1000 check` says it, too.
`recording_start` then ends as `recording-off` with the same reason, and the other tools for recordings are
missing. A T1000 that was built without FFmpeg has none of them; see [DEVELOPMENT.md](DEVELOPMENT.md).

Other programs use the same commands as `recording.start` and so on; see
[PUBLIC-API.md](PUBLIC-API.md). The recorder is a plugin that uses only what every
plugin can use: `include/t1000/plugin.h`, `pictures.h`, `sound.h` and `page_log.h`.
