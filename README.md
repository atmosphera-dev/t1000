<img src="packaging/icons/hicolor/128x128/apps/t1000.png" width="128" height="128"
  alt="The logo of T1000: a dark box with a glowing red scanner line">

# T1000

A browser for AI agents that you can watch, and take over whenever you want.

Your agent opens pages, reads them as text, clicks, types, and tests web sites. It can be Claude
Code, OpenCode, or anything else that speaks [MCP](https://modelcontextprotocol.io). The browser
itself has no window. Instead, a page in your own browser shows what the agent sees. Is there a
login or a captcha, or does the agent go wrong? Take control, do it yourself, and give control back.

![The viewer: on the left the page that the agent sees, on the right who has control](docs/images/viewer.png)

It runs on your machine and needs no account. It is made for people who let agents work on the web,
and for those who build web sites and want an agent to test them.

**This is an early version.** It works, but details can still change with every release.

## Install

You need Linux on x86-64. On Arch Linux, take
[t1000-bin](https://aur.archlinux.org/packages/t1000-bin) from the AUR:

```sh
sudo pacman -S --needed base-devel git
git clone https://aur.archlinux.org/t1000-bin.git
cd t1000-bin
makepkg -si
```

Without the AUR, take the archive: [docs/INSTALL.md](docs/INSTALL.md) says how, and what T1000 needs
on other distributions.

Then see if it works on your machine. The last line should be `Result: ok`; if not, the lines
above it say why.

```sh
t1000 check
```

## Start

```sh
t1000 serve --viewer
```

T1000 runs until you press Ctrl+C. When it is ready, it prints a link. Open it in your browser: that
is the viewer. It says "No session yet" until an agent opens a page. The link is new after every
start. Keep it to yourself, because whoever has it can use your sessions.

To have T1000 always there, let systemd start it when you log in. `t1000 viewer` prints the link then:

```sh
systemctl --user enable --now t1000
t1000 viewer
```

## Connect your agent

Start T1000 first, and then the agent, as the same user.

**Claude Code:**

```sh
claude mcp add --scope user t1000 -- t1000-mcp-stdio
```

**OpenCode 2:** put this into `~/.config/opencode/opencode.json`. Recommended: `"codemode": false`
shows the compact tools directly.

```json
{
  "mcp": {
    "servers": {
      "t1000": {"type": "local", "command": ["t1000-mcp-stdio"], "codemode": false}
    }
  }
}
```

Code Mode (`"codemode": true`) offers tool discovery and JavaScript calls instead.
In the latest Qwen 9B first attempts, direct tools finished 6/8 tasks and Code Mode 3/8,
versus 4/8 each before tool consolidation. Code Mode made more wrong calls.
Historically, 0.1.0 DeepSeek finished 8/8 with Code Mode, but its provider-limited direct
run did not establish an advantage. Later strong-model attempts were provider-refused;
the latest strong-model comparison was not run. See [the measured limits](docs/AGENTS-GUIDE.md#connect).

**Others**, like Codex, Cursor and Claude Desktop: let them start the program `t1000-mcp-stdio` as an
MCP server. See the [guide for agents](docs/AGENTS-GUIDE.md#connect).

Now tell your agent, for example:

> Use t1000 to open example.com, and ask me for help with it.

Look at the viewer: the page is there, and the agent asks for you.

## What an agent can do

- **Use pages.** It gets a page as short text, with a name for everything it can click or fill in.
  When it reads the page again, it gets only what has changed. It can also take pictures, use
  the mouse and the keyboard, and exchange files.
- **Test web sites.** Console, network requests, styles, load times, dark mode, slow networks, time
  zones, and a mouse that moves like a hand.
- **Record.** A video with sound, and a list of all steps with pictures and errors. Afterwards an agent
  can find the step at which something broke. See [docs/RECORDING.md](docs/RECORDING.md).
- **Work side by side.** Each session has cookies and logins of its own. None of them are those of
  your usual browser.
- **Browse without advertisements and trackers.** They are blocked in every session.

## Take control

One side at a time has control: the agent, or you.

- Press **Take control** at any time to click and type in the page. The agent waits. It can also
  ask for you by itself.
- Press **Give control** when you are done. The agent hears what you did, and goes on.
- **The agent sees what you type, passwords too.** Switch on **Blindfold the agent** before you type
  something private. It then sees nothing of the page until you give control back. What is still on
  the page at that moment, it can see again.

## Settings

T1000 needs no configuration. If you want one, for example to turn off ad blocking, open sites with
certificates of their own, or use T1000 from another machine, write
`~/.config/t1000/config.json`: see [docs/CONFIGURATION.md](docs/CONFIGURATION.md).

## Known limits

- It runs on Linux x86-64 only. It has been tried on Arch Linux and on Debian 13.
- Recording needs FFmpeg 9, as Arch Linux has it. Without that, recording is off and all else works.
- The first page of a session takes a few tenths of a second longer than the others, because of the ad
  blocking.
- A page with something that moves all the time can keep one or two CPU cores busy while an agent works with
  it or somebody watches. About 10 seconds after the last one it rests.
- Ad blocking is strict. Now and then it hides something that is no advertisement.
- Videos are decoded on the CPU. YouTube may stop a video after a while, because it takes T1000 for a
  bot.
- Pages are drawn on the graphics card if there is one. Nobody has tried that with NVIDIA yet.
- In a virtual machine with a virtual graphics card, the first page after a start can crash, before T1000 goes on
  with the CPU. There, put `{"graphics": {"card": "none"}}` into `~/.config/t1000/config.json`.
- A page that was open under a blindfold has to be loaded again before an agent can run
  scripts in it or look at its styles.

## More

| Read | For |
|---|---|
| [docs/INSTALL.md](docs/INSTALL.md) | The archive, other distributions, what T1000 needs, how to remove it |
| [docs/CONFIGURATION.md](docs/CONFIGURATION.md) | All settings |
| [docs/AGENTS-GUIDE.md](docs/AGENTS-GUIDE.md) | How to connect agents, and what each tool does |
| [docs/PUBLIC-API.md](docs/PUBLIC-API.md) | Using T1000 from a program of your own |
| [docs/PLUGINS.md](docs/PLUGINS.md) | Adding commands to T1000 in C, C++ or Rust |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | Building and changing T1000 |
| [CHANGELOG.md](CHANGELOG.md) | What is new |

Something does not work? Open an [issue](https://github.com/atmosphera-dev/t1000/issues), with what
`t1000 check` prints.

## License

T1000 is free software under the [AGPL-3.0-or-later](LICENSE). The engine is
[Alloy](https://github.com/atmosphera-dev/alloy), which is built on Chromium, Brave and CEF.

These parts are the work of others:

| Part | From | License |
|---|---|---|
| The [public suffix list](https://publicsuffix.org) in the viewer | Its contributors, unchanged | [MPL-2.0](LICENSES/MPL-2.0.txt) |
| The filter lists for ad blocking | uBlock Origin, EasyList, Brave and others | Several, see their [notices](https://github.com/atmosphera-dev/t1000/blob/main/lists/NOTICES.md) |
