# T1000

T1000 is an agent-first headless browser built on
[Alloy](https://github.com/atmosphera-dev/alloy). AI agents drive it over MCP
to do work on the web and to test web development. It has no windows of its own;
people can watch, and take control whenever they want to.

**Status:** early development. Agents can browse over MCP: read and use pages, take
screenshots, and exchange files with them. People can watch and take control in a page that T1000
serves.

## Check your machine

Linux x64 only. Build T1000 as described in
[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md), then:

```sh
build/dist/lib/t1000 check
build/dist/lib/t1000 check --url http://localhost:8080/
```

This starts a guest session, opens the page if you gave one, closes the session
and reports what happened.

| Option | Meaning |
|---|---|
| `--url URL` | Open this page in the session |
| `--allow-unprotected` | Run without Alloy's write protection. T1000 never turns it off by itself |
| `--json` | Print the report as one JSON object |
| `--timeout SECONDS` | Give up after this long (default 60) |

| Exit code | Meaning |
|---|---|
| 0 | It worked |
| 1 | The session or the page failed; the report says why |
| 2 | Wrong arguments |
| 3 | `libcef.so` is not the Alloy build T1000 was made for |

Guests need user namespaces, and Landlock ABI 3 or newer (Linux 6.2) for the
write protection.

## Run it

```sh
build/dist/lib/t1000 serve
```

This starts T1000 with its MCP server, its public API and the plugins your
configuration names, prints one line when it is ready, and runs until it gets
SIGTERM or SIGINT (Ctrl+C). It then closes all sessions. A second signal ends them
without waiting for their pages.

The configuration is `~/.config/t1000/config.json` (or in `$XDG_CONFIG_HOME`), or
the file you give with `--config FILE`. Everything in it is optional, and comments
are allowed:

```jsonc
{
  "sessions": {
    "idle_timeout_minutes": 480, // Close a session nobody uses. 0: never
    "max": 0                     // Sessions open at a time. 0: no limit
  },
  "input": {
    "pointer": "direct"          // "natural": the mouse moves as a person's does
  },
  "adblock": {
    "enabled": true,             // false: show advertisements. See "Ad blocking"
    "lists": "/srv/lists"        // Else those that T1000 brings
  },
  "graphics": {
    "card": "auto"               // "none", or one like "/dev/dri/renderD128"
  },
  "mcp": {
    "enabled": true,             // false: no MCP server
    "listen": "127.0.0.1",       // See "Use it from other machines"
    "port": 0                    // 0: any free port
  },
  "api": {
    "socket": {"enabled": true},    // false: no socket for other programs
    "websocket": {"enabled": false} // See "Use it from other programs"
  },
  "recorder": {
    "enabled": true,             // false: no commands for recording
    "folder": "/srv/recordings"  // Else ~/.local/share/t1000/recordings
  },
  "certificates": {
    "defaults": true,            // See "Sites with a certificate of their own"
    "accept": []
  },
  "plugins": [
    // Started in this order. A relative path starts at this file.
    {"path": "/opt/t1000/example.so", "config": {"what": "the plugin needs"}}
  ]
}
```

A session that only one agent has used closes after 30 minutes without use, if that agent is gone and nobody
watches or records it. With `"idle_timeout_minutes": 0` no session closes by itself.

| Exit code | Meaning |
|---|---|
| 0 | It was stopped by a signal |
| 1 | A plugin or the public API did not start; the message says which and why |
| 2 | Wrong arguments or configuration |
| 3 | `libcef.so` is not the Alloy build T1000 was made for |

Plugins run inside T1000 with all its rights, so only use ones you trust.

### Graphics card

T1000 draws pages on a graphics card if the machine has one, also on one that is part of the
processor. That takes work off the CPU above all while something moves, and WebGL is much faster.
Otherwise the CPU draws them. For the card it needs

- a user that may open `/dev/dri/renderD*`. On most systems that is the group `render`:
  `sudo usermod -aG render USER`, then sign in again;
- the driver of the card for EGL and GBM: on Debian and Ubuntu the packages `libegl1`, `libgbm1` and
  `libgl1-mesa-dri`.

T1000 says when it starts what draws the pages, and `t1000 check` and the command
`session.protection` say it, too, with the reason if it is the CPU. A card that turns out not to work
is not tried again until the next start. With several cards T1000 takes the first that works;
`graphics.card` names another one, also by a link that stays the same like those in
`/dev/dri/by-path/`, and `"none"` leaves the drawing to the CPU.

### Ad blocking

T1000 blocks advertisements and trackers, and hides what is left of them, in every session. It
does so with the filter lists that Brave has on by default, and their scripts. They are part of
T1000, in `lists` beside its program, and never change by themselves. The first page of a session
comes about 0.7 seconds later with them.

`"enabled": false` in `adblock` turns it off. For lists of your own, `adblock.lists` names a
directory laid out as
[Alloy describes it](https://github.com/atmosphera-dev/alloy/blob/v0.3.6/docs/data-directory.md).
T1000 says when it starts whether it blocks advertisements, and `t1000 check` says it, too.

The lists are the work of others and have licenses of their own: see
[lists/NOTICES.md](lists/NOTICES.md). [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#the-filter-lists)
tells how to get newer ones.

### Sites with a certificate of their own

Development servers and devices at home often have a certificate that browsers do not
trust. T1000 opens such a site only if a rule fits its name **and** the address the name
leads to. These rules are always there, unless `certificates.defaults` is `false`:

| Names | Only at |
|---|---|
| `localhost`, `*.localhost`, `*.test`, `127.0.0.1`, `[::1]` | This machine |
| `*.home` | The local network: private, link-local and unique local addresses |

`certificates.accept` adds more:

```jsonc
"accept": [
  {"name": "nas.example.com", "addresses": "local-network"},
  // With the SHA-256 of a certificate, only that one counts for this name
  {"name": "*.lab.example.com", "addresses": "any", "fingerprint": "3f9a..."}
]
```

| Key | Meaning |
|---|---|
| `name` | A host, or `*.` and what it ends with. `*.home` fits `nas.home` and `a.nas.home`, not `home` |
| `addresses` | `this-machine`, `local-network` (without this machine) or `any` |
| `fingerprint` | Can be left out. If a rule for a name has one, rules without one do not count for that name, and only a person can accept another certificate there |

If the address is not known, as behind a proxy, no rule fits. What the browser forbids
altogether, like a revoked certificate or one of a site that insists on a trusted one
(HSTS), no rule can allow. Any other site stays closed, and the agent hears why. An agent
or a person can then accept that one certificate for the rest of the session.

## Connect an agent

Agents use T1000 over MCP. The easiest way is `t1000-mcp-stdio`, which MCP clients
start as a program and which finds the running T1000 by itself:

```json
{"mcpServers": {"t1000": {"command": "/path/to/t1000-mcp-stdio"}}}
```

The build puts it into `build/rust/release/`, or `build/rust/debug/` for a Debug build.
[docs/AGENTS-GUIDE.md](docs/AGENTS-GUIDE.md) says how to set up the common clients
and what the tools do; [docs/MCP-STDIO.md](docs/MCP-STDIO.md) is about the program.

Clients that speak Streamable HTTP can connect directly. T1000 writes the address
and an access token to `$XDG_RUNTIME_DIR/t1000/mcp.json`, which only you can read.
Both are new after every start, unless you set `mcp.port` and `mcp.token_file`.
Every request needs the header `Authorization: Bearer TOKEN`. Whoever has the token
can use all sessions. T1000 supports MCP 2026-07-28 and older clients, without MCP
sessions.

Only one T1000 of a user can offer MCP at a time. A second one needs
`"mcp": {"enabled": false}`.

### Use it from other machines

T1000 only listens on its own machine unless you name another address:

| Key in `mcp` | Meaning |
|---|---|
| `listen` | The address to listen on, or a name for it. `0.0.0.0` for all |
| `port` | A fixed port |
| `token_file` | A file with a token of your own, one line of printable ASCII |
| `hosts` | More names clients use for this machine. Needed with `0.0.0.0`: requests with an unknown name in `Host` are refused |
| `origins` | Web pages that may connect, like `https://example.com:443`. All others are refused |

T1000 speaks HTTP without TLS, so the token crosses the network readable. Put a
proxy with TLS in front, or use a VPN or an SSH tunnel.

## Use it from other programs

Any program of the same user can connect to `$XDG_RUNTIME_DIR/t1000/api.sock`, call
all commands and hear what happens. [docs/PUBLIC-API.md](docs/PUBLIC-API.md) describes
the protocol, and [docs/examples/t1000_client.py](docs/examples/t1000_client.py) is a
small client in Python. Only one T1000 of a user can offer the API at a time.

Web pages and programs on other machines need a WebSocket, which is off unless you
set `api.websocket.enabled`. T1000 then writes its address and an access token to
`$XDG_RUNTIME_DIR/t1000/api.json`. `api.websocket` has the same keys as `mcp`:
`listen`, `port`, `token_file`, `hosts` and `origins`, with the meaning described under
"Use it from other machines" above. It has no TLS either.

With the WebSocket on, T1000 also serves the page for people who watch and take control, at the
same port. `t1000 viewer` prints its link. Whoever has the link can use all sessions, as
the token is in it. The page shows what an agent sees, and says when it asks for help.
To click or type, take control: the agent then waits until you give it back. Meanwhile you can
blindfold the agent, for example to type a password.

## Record what happens

An agent, or any other program, can record a session: a video with sound, and all steps
with pictures, errors, requests and dialogs. [docs/RECORDING.md](docs/RECORDING.md) says how, and what is in it.

## Write a plugin

A plugin is a shared library. [include/t1000/plugin.h](include/t1000/plugin.h)
describes the interface, and is all a plugin in C needs. `pictures.h`, `sound.h` and
`page_log.h` beside it are for plugins that want to know what tabs show and play, and what
their pages say and load. The interface is version 0: it may change with every release.

| Language | Use | Example |
|---|---|---|
| C11 | `include/t1000/plugin.h` | [tests/plugins/visit.c](tests/plugins/visit.c) |
| C++17 | `include/t1000/plugin.hpp` | [tests/plugins/visit.cc](tests/plugins/visit.cc) |
| Rust | the crate in [rust/t1000-plugin](rust/t1000-plugin) | [rust/t1000-plugin/examples/visit.rs](rust/t1000-plugin/examples/visit.rs) |

## License

AGPL-3.0-or-later. See [LICENSE](LICENSE).

| Part | From | License |
|---|---|---|
| [viewer/public_suffix_list.dat](viewer/public_suffix_list.dat) | The [Public Suffix List](https://publicsuffix.org), unchanged | [MPL-2.0](LICENSES/MPL-2.0.txt) |
| [lists/](lists/) | uBlock Origin, EasyList, Brave and others | GPL-3.0, CC-BY-3.0, MPL-2.0, MIT and BSD-3-Clause: [lists/NOTICES.md](lists/NOTICES.md) |
