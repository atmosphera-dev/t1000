# T1000

T1000 is an agent-first headless browser built on
[Alloy](https://github.com/atmosphera-dev/alloy). AI agents drive it over MCP
to do work on the web and to test web development. It has no windows of its own;
people can watch, and help when the agent asks.

**Status:** early development. T1000 can check whether it runs on your machine,
and run plugins that drive browser sessions. There is no MCP server yet.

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

This starts T1000 with the plugins your configuration names, prints one line when
it is ready, and runs until it gets SIGTERM or SIGINT (Ctrl+C). It then closes all
sessions. A second signal ends them without waiting for their pages.

The configuration is `~/.config/t1000/config.json` (or in `$XDG_CONFIG_HOME`), or
the file you give with `--config FILE`. Everything in it is optional, and comments
are allowed:

```jsonc
{
  "sessions": {
    "idle_timeout_minutes": 480, // Close a session nobody uses. 0: never
    "max": 0                     // Sessions open at a time. 0: no limit
  },
  "plugins": [
    // Started in this order. A relative path starts at this file.
    {"path": "/opt/t1000/example.so", "config": {"what": "the plugin needs"}}
  ]
}
```

| Exit code | Meaning |
|---|---|
| 0 | It was stopped by a signal |
| 1 | A plugin did not load or start; the message says which and why |
| 2 | Wrong arguments or configuration |
| 3 | `libcef.so` is not the Alloy build T1000 was made for |

Plugins run inside T1000 with all its rights, so only use ones you trust.

## Write a plugin

A plugin is a shared library. [include/t1000/plugin.h](include/t1000/plugin.h)
describes the interface, and is all a plugin in C needs. The interface is version
0: it may change with every release.

| Language | Use | Example |
|---|---|---|
| C11 | `include/t1000/plugin.h` | [tests/plugins/visit.c](tests/plugins/visit.c) |
| C++17 | `include/t1000/plugin.hpp` | [tests/plugins/visit.cc](tests/plugins/visit.cc) |
| Rust | the crate in [rust/t1000-plugin](rust/t1000-plugin) | [rust/t1000-plugin/examples/visit.rs](rust/t1000-plugin/examples/visit.rs) |

## License

AGPL-3.0-or-later. See [LICENSE](LICENSE).
