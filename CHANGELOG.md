# Changelog

What is new in each release of T1000. Before 1.0.0, what programs and plugins use can change with every
release; this file then says so.

## Unreleased

- A Debian package beside the archive, with a recorder built for Debian 13's FFmpeg 7 and an
  AppArmor allowance for Ubuntu. Missing FFmpeg leaves the browser usable, with recording off.
- Tags build and try Linux packages on GitHub before making the release. A manual run on a branch
  produces the same files for testing, without making a release.

## 0.1.3 - 2027-01-01

- Agents see 24 tools instead of 47, or 32 instead of 55 where recording is on, and the descriptions are shorter.
  Without the tools for recordings that is about 7,600 tokens instead of 11,500 in each request. `page_act` also types, presses keys and scrolls. New are `page_mouse`, `page_inspect`, `page_answer`,
  `tab_go`, `help`, `download` and `clipboard`; `tab_emulate` also changes the size. The old names still work, but
  are not listed: if you allow or forbid single tools in your agent, look at that again.
- A call with a parameter that is missing or belongs to another action is refused, and says what is needed.
- `page_read` stops after about 12,000 characters instead of 30,000, and says how to read on from there, with the
  headings of the rest. Lines that an agent has not got yet are never told as known.
- A reference that no longer works comes with the reason: the element is gone, or the tab has gone to another page,
  back, forward, or has loaded again.
- An action says when the tab is loading another page. `wait` needs no tab if there is only one.
- Asking a person for help can hide the page in the same step, with `private`, and waits by itself for up to 50
  seconds. What they do while the page is hidden is not told.
- The size of a request is called `transferred`, and not `bytes`. Recordings from before keep the old name.
- `page_scroll` no longer goes back on pages that move sideways or are written from top to bottom.
- After an update under a running T1000, the error says to restart it, and not to install it again.

## 0.1.2 - 2027-01-01

- Sessions open again on machines where the graphics card crashes the engine, as it can happen in virtual
  machines. T1000 now tries each card by itself, before any agent uses it, and takes the next one or the CPU if
  that fails. On such a machine the first session after a start waits some seconds for it.
- `t1000 check` does the same trial, and says why a card is not used.
- If two sessions in a row fail before a picture of theirs was read, new ones no longer use that card.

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
- On a machine where the graphics card crashes the engine, like some virtual machines, sessions do not open. Fixed
  in 0.1.2. Before that, `{"graphics": {"card": "none"}}` in `~/.config/t1000/config.json` helps.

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
