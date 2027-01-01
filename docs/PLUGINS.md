# Write a plugin for T1000

A plugin adds commands to T1000, which agents and programs can then call, or does something with what
happens in the sessions. The MCP server and the recorder are plugins themselves.

A plugin is a shared library. [include/t1000/plugin.h](../include/t1000/plugin.h)
describes the interface, and is all a plugin in C needs. `pictures.h`, `sound.h` and
`page_log.h` beside it are for plugins that want to know what tabs show and play, and what
their pages say and load.

In the `requests` from `page_log.h`, `transferred` counts bytes over the connection,
not the decoded body's size, just as in `network.list` and `network.read`.
The recorder keeps that key as it came. Recordings made before the rename keep
`bytes` as stored, including recorded call answers; T1000 does not rewrite or
migrate them. See [RECORDING.md](RECORDING.md).

**The interface is version 0: it may change with every release.** T1000 refuses a plugin that was built for
another version of it, and says so.

| Language | Use | Example |
|---|---|---|
| C11 | `include/t1000/plugin.h` | [tests/plugins/visit.c](https://github.com/atmosphera-dev/t1000/blob/main/tests/plugins/visit.c) |
| C++17 | `include/t1000/plugin.hpp` | [tests/plugins/visit.cc](https://github.com/atmosphera-dev/t1000/blob/main/tests/plugins/visit.cc) |
| Rust | the crate in [rust/t1000-plugin](https://github.com/atmosphera-dev/t1000/tree/main/rust/t1000-plugin) | [rust/t1000-plugin/examples/visit.rs](https://github.com/atmosphera-dev/t1000/blob/main/rust/t1000-plugin/examples/visit.rs) |

To use a plugin, name it in the [configuration](CONFIGURATION.md) under `plugins`. It runs inside T1000 with
all its rights.

## Its license

**The AGPL-3.0-or-later applies to plugins, too**: they are built with T1000's headers or its crate, which are
under that license, and run as a part of T1000. Keep that in mind before you pass one on.
