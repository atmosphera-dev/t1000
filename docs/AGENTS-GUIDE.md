# Use T1000 from an agent

T1000 is a browser that agents drive over MCP. This page says how to connect a
client and what the tools do. Every tool also describes itself to the agent.

## Connect

Start T1000 as the user the agent runs as:

```sh
build/dist/lib/t1000 serve
```

Then add `t1000-mcp-stdio`, which finds the running T1000 by itself, also when T1000
has been restarted in the meantime. The build puts it into `build/rust/release/`, a
Debug build into `build/rust/debug/`.

| Client | How |
|---|---|
| Claude Code | `claude mcp add --scope user t1000 -- /path/to/t1000-mcp-stdio` |
| Codex | `codex mcp add t1000 -- /path/to/t1000-mcp-stdio` |
| Claude Desktop, Cursor and others with an `mcpServers` file | `{"mcpServers": {"t1000": {"command": "/path/to/t1000-mcp-stdio"}}}` |
| OpenCode 2 | `opencode mcp add t1000 --global -- /path/to/t1000-mcp-stdio`, or in `opencode.json`: `{"mcp": {"servers": {"t1000": {"type": "local", "command": ["/path/to/t1000-mcp-stdio"]}}}}` |

`claude mcp list` and `opencode mcp list` then say `connected`. Claude Code checks only in
folders in which you have started it before. OpenCode's list can still be empty right
after its start; ask again.

Start T1000 before the client. A client that did not find it gives up until you connect
again: in Claude Code with `/mcp reconnect t1000`, in OpenCode with `/mcps` or
`opencode service restart`.

A client that speaks Streamable HTTP can connect directly. For a fixed address and
token, set `mcp.port` and `mcp.token_file` in the
[configuration](../README.md#run-it), and send the header
`Authorization: Bearer TOKEN`. Like this the token is not in the client's settings:

```sh
# Claude Code, which needs T1000_TOKEN in its environment
claude mcp add --scope user --transport http t1000 http://127.0.0.1:PORT/mcp \
  --header 'Authorization: Bearer ${T1000_TOKEN}'
# OpenCode 2, which reads the token file
opencode mcp add t1000 --global --url http://127.0.0.1:PORT/mcp \
  --header 'Authorization=Bearer {file:~/.config/t1000/token}'
```

OpenCode says `needs authentication` when the token is wrong or missing. There is
nothing to sign in to then: correct the token.

For other machines see
[Use it from other machines](../README.md#use-it-from-other-machines); for problems
with the wrapper see [MCP-STDIO.md](MCP-STDIO.md).

## The usual way

1. `session_open`, then `tab_open` with the session it returns.
2. `tab_goto` with `"read": true` returns the page as text:

   ```
   Page: "Sign up"
   Tab: t-0123, viewport 1280x800

   - heading "Sign up" [ref=e1] [level=1]
   - textbox "Name" [ref=e2] [required]
   - button "Create account" [ref=e3]
   ```

3. `page_act` with a `ref` and an action: `set-value` for a field, `press` for a
   button, link, checkbox or option. With `"read": true` it returns the page as it
   is once it has reacted.
4. `session_close` at the end. A session stays open when its client is gone, until
   nobody has used it for 8 hours.

A ref means the same element until that is gone from the page. A result says that
the browser has done something, not that the page has reacted to it: use `wait`
where that takes time.

## The tools

| Tool | What it does |
|---|---|
| `session_open`, `session_list`, `session_close` | Sessions. Each has cookies, logins and a clipboard of its own. `protected` says whether it is kept from writing to the files of this machine |
| `tab_open`, `tab_close`, `tab_resize` | Tabs and the size of their viewport |
| `tab_goto` | Goes to a URL |
| `tab_back`, `tab_forward`, `tab_reload`, `tab_stop` | The buttons beside the address bar |
| `certificate_accept` | Opens a site whose certificate the browser does not trust. See below |
| `popup_accept`, `popup_refuse` | Windows that pages open. The event `popup.offered` tells of them |
| `page_read` | The page, or one element, as text |
| `page_screenshot` | A picture of the tab, or of one element |
| `page_act` | Uses an element: press, set-value, select-text, expand, hover and more |
| `page_click`, `page_drag`, `page_scroll` | The mouse, at a position |
| `page_type`, `page_press` | The keyboard |
| `wait` | Until the page has loaded, an element is there, gone or changed, an event has come, or a person is done |
| `events_read` | What happened in a session, from any point on |
| `download_list`, `download_read`, `download_remove` | Files the pages have downloaded |
| `files_answer`, `files_refuse` | Files for a page that asks for them |
| `clipboard_read`, `clipboard_write` | The session's clipboard |
| `help_ask`, `help_status`, `help_withdraw` | A person's help |
| `blindfold_on`, `blindfold_off` | Hides the session from agents |
| `recording_start`, `recording_stop` | A video of a session, and all steps with pictures. See [RECORDING.md](RECORDING.md) |
| `recording_list`, `recording_steps`, `recording_step`, `recording_picture`, `recording_compare`, `recording_delete` | What was recorded |

Results have the `url` of the tab when it is not the one this agent knows: after a
redirect or a link, or when somebody else has used the tab.

Results also have `events`: what happened in the session since this agent's last
call, such as a download, a file picker, a crash or a person's input. T1000 tells
agents apart by the `t1000-mcp-stdio` each one has started. Agents that connect over
HTTP are told apart only by the name of their client, so two with the same name share
these.

## Sites with a certificate of their own

T1000 opens development servers on this machine and `*.home` sites in the local network
although their certificates are not trusted, and tells of it with the event
`certificate.accepted`. More such rules can be in the
[configuration](../README.md#sites-with-a-certificate-of-their-own).

Any other site with such a certificate stays closed. `tab_goto` then ends as
`certificate-refused` and says what is wrong and which address the name led to. What an
agent should do:

1. Ask itself whether that is to be expected: a device or a test server that the task is
   about often has such a certificate, a public site does not. A public name that leads to
   an address in the local network is a warning sign, and so is another certificate than
   the one accepted before.
2. If all is well, call `certificate_accept` with the `host`, `port` and `fingerprint` from
   the details, then `tab_goto` again. It counts for this certificate at this address, until
   the session ends.
3. If in doubt, ask the user, or a person with `help_ask`. They can accept it as well.

A page can also need something from another site with such a certificate. It loads without
it, and the event `certificate.refused` with `"for": "resource"` tells of it.

## Help from a person

An agent asks with `help_ask` and waits with `wait` until `help-ended`. Meanwhile
it can look, but not act. When the person gives the session back, the agent gets a
list of what they did, so a person can also show an agent how something is done.

**The agent sees everything a person types, also passwords**, unless a blindfold is
on. An agent turns it on with `blindfold_on` before it asks for something private;
a person can turn it on at any time. While it is on, no agent gets anything of the
pages, and nothing of that time is told later. Files that were downloading while it was
on stay hidden from agents.

Text that was copied while it is on can only be pasted by a person: a page does not get
it if an agent has used its tab since. When the blindfold ends, that text is gone from
the clipboard. A person who still needs it copies it again. What a page shows at that
moment, agents can see. All other pages are gone from the history of the session's tabs,
also those from before the blindfold: there is no way back, so use `tab_goto`.

The blindfold ends when the person gives the session back, or with `blindfold_off`. One
that a person turned on can only be turned off by a person.

A person watches and helps in the page that T1000 serves. `t1000 viewer` prints its link,
once `api.websocket.enabled` is on; see [the README](../README.md#use-it-from-other-programs).
