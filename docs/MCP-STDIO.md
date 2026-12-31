# T1000 for MCP clients that speak stdio

`t1000-mcp-stdio` connects an MCP client that starts its servers as programs
to the T1000 service that is already running. It relays messages and does
nothing else: it never starts or stops T1000. Clients that speak Streamable
HTTP can connect to the service directly and do not need it.

It works with T1000 only. For other MCP services, use
[mcp-proxy](https://github.com/sparfenyuk/mcp-proxy) or
[mcp-remote](https://github.com/geelen/mcp-remote).

## Build

The package and the archive of T1000 have the program. To build it alone, install Rust with
[rustup](https://rustup.rs), which picks the version in `rust-toolchain.toml`. You also need a C compiler.

```sh
cd rust
cargo build --release --locked
cargo test --locked
```

The program is `rust/target/release/t1000-mcp-stdio`. A build of T1000 with CMake
makes it too, as `build/rust/release/t1000-mcp-stdio`, or in `build/rust/debug/` with
`-DCMAKE_BUILD_TYPE=Debug`. You can copy it anywhere.

## Set up a client

Most clients read a JSON file like this one:

```json
{
  "mcpServers": {
    "t1000": {
      "command": "/path/to/t1000-mcp-stdio"
    }
  }
}
```

Start T1000 with `t1000 serve --viewer` as the same user. The program finds it by the
file `$XDG_RUNTIME_DIR/t1000/mcp.json`, or `/run/user/UID/t1000/mcp.json` if the
client does not pass that variable on. T1000 can be restarted at any time; the
next request finds it. Start it before the client, though: most clients give up on
a server that has failed at their start, until you tell them to connect again.

For a service elsewhere, give its address and a file with the access token:

```json
{
  "mcpServers": {
    "t1000": {
      "command": "/path/to/t1000-mcp-stdio",
      "args": ["--url", "https://host.example/mcp", "--token-file", "/home/me/.config/t1000/token"]
    }
  }
}
```

Use `https` unless the service is on the same machine: with `http` the token
crosses the network readable. Proxy settings are ignored.

## If it does not work

The client gets an error for each request that could not be relayed. Problems
that belong to no request go to stderr, which most clients keep in a log.

| Message | What to do |
|---|---|
| T1000 is not running | Start it with `t1000 serve`, as the same user |
| other users have access to it | `chmod 600` the named file |
| it belongs to another user | Run the client as the user T1000 runs as, or use a token file of your own |
| did not accept the access token | Put the current token into the file for `--token-file` |
| The connection to T1000 broke before the answer came | Check what the request did before you repeat it |

The program supports MCP 2026-07-28 and older clients that start with
`initialize`, up to 2025-11-25. It keeps no MCP sessions and refuses a service
that wants them. A message may have up to 64 MB. The `Mcp-Param-*` headers that a
tool can ask for with `x-mcp-header` are not sent; T1000's tools do not use them.
