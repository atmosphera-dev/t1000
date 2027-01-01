# Changelog

What is new in each release of T1000. Before 1.0.0, what programs and plugins use can change with every
release; this file then says so.

## Unreleased

- Shorter MCP descriptions and Code Mode guidance distinguishing handle objects
  from page text, with a copyable example.
- Related MCP operations share nine tools: `page_mouse`, `page_act`, `page_inspect`,
  `tab_go`, `tab_emulate`, `page_answer`, `help`, `download` and `clipboard`.
  Calls use a flat action selector (`what` for inspection) and the selected operation's
  fields, with strict per-operation validation. Older names and parameters remain
  accepted but unlisted. Core commands and browser behavior are unchanged.
- Implementation-only integer limits are omitted from MCP schemas, but still
  checked by T1000. Page text, element inspection, screenshots and grouped page
  inspection are marked read-only; console and network inspection still start listeners.
- OpenCode still recommends direct tools; Code Mode is an optional integration.

## 0.1.1 - 2026-12-31

- An open page that nobody reads costs next to nothing, also if something in it moves all the time. A
  Wikipedia article that is left alone took 128 % of a CPU core before, and takes about 4 % now.
- `page_scroll` goes the whole way, and not just one screen. It says how far it went and whether that is the end.
- Sessions start faster: 20 at once with a page each in less than 5 seconds instead of 6 to 7.
- The sound of a tab is taken only while somebody listens.
- `tab_goto` to a film or a sound file returns the status of the server, and not 0.
- Pages of developer.mozilla.org (MDN) no longer end the session. Any page could do that with a frame whose
  server clears the data of its site.
- The engine is Alloy 0.3.9.

### Known limits

As for 0.1.0, but for these:

- A page with something that moves all the time can keep one or two CPU cores busy while an agent works with
  it or somebody watches. About 10 seconds after the last one it rests.
- In a virtual machine with a virtual graphics card, the first page after a start can crash, before T1000 goes on
  with the CPU. There, put `{"graphics": {"card": "none"}}` into `~/.config/t1000/config.json`.

## 0.1.0 - 2026-12-31

The first release.

### For agents, over MCP

- Open pages, read them as short text, and use everything on them: click, fill in, scroll, drag, press
  keys, answer dialogs, sign in, and exchange files.
- Read a page again and get only what has changed.
- Take pictures of a page or of one element.
- Test web sites: console, network requests, styles, speed, dark mode, slow networks, other languages and time
  zones, and a mouse that moves like a hand.
- Work in sessions with cookies and logins of their own, side by side with other agents.
- Connect with `t1000-mcp-stdio`, which finds the running T1000 by itself, or over HTTP.

### For people

- Watch what agents do, with sound, on a page in your browser: `t1000 serve --viewer`.
- Take control at any time and give it back. An agent can also ask for you.
- Blindfold the agent while you type something private.
- Record a session as a video, with all steps, pictures, errors and requests, in which an agent can search.
- No advertisements, trackers and cookie notices, with the filter lists that Brave has on by default.
- Pages are drawn on the graphics card if there is one.
- Development servers on this machine, and `*.home` sites in the local network, open although their
  certificates are not trusted.

### For programs

- A public API on a local socket and a WebSocket, with live pictures and sound.
- Plugins in C, C++ and Rust.

### Known limits

- Linux x86-64 only. Tried on Arch Linux and on Debian 13.
- Recording needs FFmpeg 9, as Arch Linux has it. Without that, recording is off and all else works.
- The first page of a session takes about 0.7 seconds longer than the others, because of the ad blocking.
- A page with something that moves all the time can keep one or two CPU cores busy, also while nobody
  looks. Close sessions that you do not need. The next version changes that.
- Pages of developer.mozilla.org (MDN) end the session a few seconds after they have loaded. This is a fault
  of the engine; the next version is to fix it.
- Ad blocking is strict, and now and then hides something that is no advertisement.
- Videos are decoded on the CPU, and YouTube may stop them after a while.
- Graphics cards from NVIDIA have not been tried.
- Scripts of agents do not reach into a page that was open under a blindfold until it is loaded again.
