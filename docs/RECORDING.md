# Record a session

T1000 can record what happens in a session: a video with sound for people, and a
history of all steps with pictures, in which an agent finds things again.

## For agents

1. `recording_start` with the `session`. Nothing else is needed; a `name` helps to
   find it later.
2. Work as always.
3. `recording_stop` with the `session`. It answers once all is written, with the
   `recording`, its `folder` and how many steps there are.

Closing the session ends its recording as well. A session has one recording at a time,
and may have several one after the other. To leave something out, pass `false` for
`video`, `sound` or `steps`.

Look at a recording with these, also while it is still running:

| Tool | Gives |
|---|---|
| `recording_steps` | What was called, with what, on which page, and what happened in between. At most 100 lines; `more_from` says where to go on. `text` finds steps by what is in them, `errors` those that failed |
| `recording_step` | One step with its whole result |
| `recording_picture` | What the tab showed `before` or `after` a step |
| `recording_compare` | What is different between the results of two steps, and whether the picture is |
| `recording_list`, `recording_delete` | All recordings, and an end to one |

Times are in seconds from the start of the recording. The `video` of a step says in
which file, and where in it, the step starts. Its `page` is there if T1000 knows it: from a
`tab_goto` until the tab goes on by itself, or until a blindfold.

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
- **Events** between the steps, like a loaded page, a download or a popup.

Pictures and files that are part of a call are left out of the history, as they are
large. If something else is missing, because the machine was too slow or a disk was
full, a `gap` in the history or `problems` in the result of `recording_stop` says so.

## What is not in it

While a session has a blindfold, **nothing** is recorded: no picture, no sound, no step
and no event. The video says "Not recorded" for that time, and the history has `paused`
and `resumed`. A step that was running when the blindfold came on is there without its
result, as `withheld`.

The same goes for what the session has kept from that time, such as a download: if a
person looks at it later, that step is `withheld`, too.

Sound starts again 0.2 seconds after the pictures, because pages make it ahead.

What is still on the page when the blindfold comes off is recorded again, like
everything an agent can see. So before that, leave the page or clear what must stay
secret.

Everything else is recorded **as it is**. That includes passwords and other private
things that are typed or shown without a blindfold. Turn it on first.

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

A T1000 that was built without FFmpeg cannot record; see
[DEVELOPMENT.md](DEVELOPMENT.md).

Other programs use the same commands as `recording.start` and so on; see
[PUBLIC-API.md](PUBLIC-API.md). The recorder is a plugin that uses only what every
plugin can use: `include/t1000/plugin.h`, `pictures.h` and `sound.h`.
