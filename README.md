# T1000

T1000 is an agent-first headless browser built on
[Alloy](https://github.com/atmosphera-dev/alloy). AI agents drive it over MCP
to do work on the web and to test web development. It has no windows of its own;
people can watch, and help when the agent asks.

**Status:** early development. The only command so far checks whether T1000 can
run on your machine.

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

## License

AGPL-3.0-or-later. See [LICENSE](LICENSE).
