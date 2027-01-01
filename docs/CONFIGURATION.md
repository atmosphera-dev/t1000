# Configure T1000

T1000 works without a configuration. If you want one, write `~/.config/t1000/config.json` (or the
same in `$XDG_CONFIG_HOME`), or name another file with `t1000 serve --config FILE`. T1000 reads it when it
starts, and says what is wrong with it if it does not start.

Everything in it is optional, and comments are allowed. These are the keys, with the values that count
without them, or an example:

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
    "websocket": {"enabled": false} // true: the viewer. See there
  },
  "recorder": {
    "enabled": true,             // false: no commands for recording. See RECORDING.md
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

Plugins run inside T1000 with all its rights, so only use ones you trust.

## Start and stop

`t1000 serve` starts T1000 with its MCP server, its public API and the plugins your configuration names.
It prints one line when it is ready, and runs until it gets SIGTERM or SIGINT (Ctrl+C). It then closes all
sessions. A second signal ends them without waiting for their pages.

| Exit code | Meaning |
|---|---|
| 0 | It was stopped by a signal |
| 1 | A plugin or the public API did not start; the message says which and why |
| 2 | Wrong arguments or configuration |
| 3 | `libcef.so` is not the Alloy build T1000 was made for |

Only one T1000 of a user can offer MCP and the public API at a time. A second one needs
`"mcp": {"enabled": false}` and `"api": {"socket": {"enabled": false}}`.

## The viewer

`t1000 serve --viewer` turns on the page on which people watch and take control. So does this, for every
start:

```json
{"api": {"websocket": {"enabled": true}}}
```

Both offer it on this machine only, unless `api.websocket` says otherwise, see
[below](#use-it-from-other-machines). `t1000 viewer` prints the link. It has a new port and a new token after
every start, unless you set `port` and `token_file`. Whoever has the link can use all sessions. That is why
`serve --viewer` writes it only to a terminal, and not into a log.

## Graphics card

T1000 draws pages on a graphics card if the machine has one, also on one that is part of the
processor. That takes work off the CPU above all while something moves, and WebGL is much faster.
Otherwise the CPU draws them. For the card it needs

- a user that may open `/dev/dri/renderD*`. On most systems that is the group `render`:
  `sudo usermod -aG render USER`, then sign in again;
- the driver of the card for EGL and GBM. On Arch Linux that is `mesa` for Intel and AMD, and
  `nvidia-utils` for NVIDIA, which nobody has tried yet. On Debian and Ubuntu it is `libegl1`,
  `libgbm1` and `libgl1-mesa-dri`.

T1000 says when it starts what draws the pages, and `t1000 check` and the command
`session.protection` say it, too, with the reason if it is the CPU. Before any agent session uses a
card, a private guest draws a small moving page and T1000 reads its colors back. This starts in the
background without delaying the ready notice; sessions opened meanwhile wait for it. Transient bad
pictures have three seconds from the loaded page's first picture to recover, within a ten-second
overall limit. A crash or a trial that cannot pass within those limits refuses the card, tries the
next one, and then uses the CPU.
The trial is not a session in the public API, the viewer or recordings. `t1000 check` uses the same
trial and reports the reason for a fallback.

A card that turns out not to work is not tried again until the next start. If two sessions in a row
fail before their first picture is read, new sessions stop using that card. Merely starting a guest
does not count as success. With several cards T1000 takes the first that works;
`graphics.card` names another one, also by a link that stays the same like those in
`/dev/dri/by-path/`, and `"none"` leaves the drawing to the CPU.

## Ad blocking

T1000 blocks advertisements and trackers, and hides what is left of them, in every session. It
does so with the filter lists that Brave has on by default, and their scripts. They are part of
T1000, in `lists` beside its program, and never change by themselves. The first page of a session
comes a few tenths of a second later with them.

`"enabled": false` in `adblock` turns it off. For lists of your own, `adblock.lists` names a
directory laid out as
[Alloy describes it](https://github.com/atmosphera-dev/alloy/blob/v0.3.9/docs/data-directory.md).
T1000 says when it starts whether it blocks advertisements, and `t1000 check` says it, too.

The lists are the work of others and have licenses of their own: see
[lists/NOTICES.md](https://github.com/atmosphera-dev/t1000/blob/main/lists/NOTICES.md). [DEVELOPMENT.md](DEVELOPMENT.md#the-filter-lists)
tells how to get newer ones.

## Sites with a certificate of their own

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

## Agents over HTTP

Most agents start `t1000-mcp-stdio`, see the [guide](AGENTS-GUIDE.md#connect), and need nothing of this.

Clients that speak Streamable HTTP can connect directly. T1000 writes the address
and an access token to `$XDG_RUNTIME_DIR/t1000/mcp.json`, which only you can read.
Both are new after every start, unless you set `mcp.port` and `mcp.token_file`.
Every request needs the header `Authorization: Bearer TOKEN`. Whoever has the token
can use all sessions. T1000 supports MCP 2026-07-28 and older clients, without MCP
sessions.

## Use it from other machines

T1000 only listens on its own machine unless you name another address. These keys are the same in `mcp`,
for agents, and in `api.websocket`, for the viewer and other programs:

| Key | Meaning |
|---|---|
| `listen` | The address to listen on, or a name for it. `0.0.0.0` for all |
| `port` | A fixed port |
| `token_file` | A file with a token of your own, one line of printable ASCII |
| `hosts` | More names clients use for this machine. Needed with `0.0.0.0`: requests with an unknown name in `Host` are refused |
| `origins` | Web pages that may connect, like `https://example.com:443`. All others are refused |

T1000 speaks HTTP without TLS, so the token crosses the network readable. Put a
proxy with TLS in front, or use a VPN or an SSH tunnel.

## Use it from other programs

Any program of the same user can connect to `$XDG_RUNTIME_DIR/t1000/api.sock`, call all commands and hear
what happens. [PUBLIC-API.md](PUBLIC-API.md) describes the protocol, and
[examples/t1000_client.py](examples/t1000_client.py) is a small client in Python.

Web pages and programs on other machines need the WebSocket, which is on together with
[the viewer](#the-viewer). T1000 writes its address and an access token to
`$XDG_RUNTIME_DIR/t1000/api.json`.
