# Install T1000

On Arch Linux, the package `t1000-bin` in the AUR does all of this: see the
[README](../README.md#install). This page is for everything else.

## What it needs

- **Linux on x86-64**, 6.2 or newer, with Landlock. T1000 uses it to keep pages from writing to your
  files.
- **User namespaces for normal users.** Most distributions have them. Ubuntu needs a profile for
  that, [see below](#ubuntu), and Arch's `linux-hardened` has them turned off.
- About 800 MB on the disk.
- **FFmpeg 9, only to record.** With another version, or none, recording is off and everything else works.

`t1000 check` tells whether all is well, and whether T1000 can record.

| System | The archive there |
|---|---|
| Arch Linux | Works, with recordings |
| Debian 13 | Works, without recordings: it has FFmpeg 7 |
| Ubuntu, Fedora and others | Not tried |

To record on a system with another FFmpeg, [build T1000 yourself](DEVELOPMENT.md). That takes FFmpeg 6 or newer.

## The archive

Each [release](https://github.com/atmosphera-dev/t1000/releases) has one.

First the packages that it needs. Most desktops have nearly all of them:

```sh
# Arch Linux
sudo pacman -S --needed alsa-lib at-spi2-core cairo ffmpeg libcups libjpeg-turbo libpng libwebp libxcomposite \
  libxdamage libxkbcommon libxrandr mesa nss pango ttf-liberation
```

```sh
# Debian 13
sudo apt-get install zstd libasound2t64 libatk-bridge2.0-0t64 libcairo2 libcups2t64 libgbm1 libnss3 \
  libpango-1.0-0 libturbojpeg0 libwebp7 libxcomposite1 libxdamage1 libxfixes3 libxkbcommon0 libxrandr2 \
  fonts-liberation
```

Then unpack the archive where it may stay:

```sh
curl -fLO https://github.com/atmosphera-dev/t1000/releases/download/v0.1.0/t1000-0.1.0-linux-x64.tar.zst
curl -fLO https://github.com/atmosphera-dev/t1000/releases/download/v0.1.0/t1000-0.1.0-linux-x64.tar.zst.sha256
sha256sum -c t1000-0.1.0-linux-x64.tar.zst.sha256
tar -xf t1000-0.1.0-linux-x64.tar.zst
```

T1000 finds its own files by where they are, so move the directory only as a whole. Links to its programs
are fine:

```sh
cd t1000-0.1.0-linux-x64
sudo ln -s "$PWD/lib/t1000" "$PWD/t1000-mcp-stdio" /usr/local/bin/
t1000 check
```

To have systemd start T1000 when you log in:

```sh
mkdir -p ~/.config/systemd/user
cp packaging/t1000.service ~/.config/systemd/user/
systemctl --user enable --now t1000
```

`t1000 viewer` prints the link of the viewer then, and `journalctl --user -u t1000` shows what T1000 has said.

## Ubuntu

Nobody has tried the archive on Ubuntu yet. What is known: Ubuntu 24.04 lets a program create user namespaces
only if an AppArmor profile allows it. `packaging/alloy-guest.apparmor.in` is the template of one.
[DEVELOPMENT.md](DEVELOPMENT.md#ubuntu-and-apparmor) shows how to fill it in and load it.

## Check a machine

`t1000 check` starts a session, opens a page if you name one, closes it and reports what
happened.

```sh
t1000 check --url https://example.com/ --screenshot example.png
```

| Option | Meaning |
|---|---|
| `--url URL` | Open this page in the session |
| `--screenshot FILE` | Save a picture of that page |
| `--allow-unprotected` | Run without write protection. T1000 never turns it off by itself |
| `--json` | Print the report as one JSON object |
| `--timeout SECONDS` | Give up after this long (default 60) |

| Exit code | Meaning |
|---|---|
| 0 | It worked |
| 1 | The session or the page failed; the report says why |
| 2 | Wrong arguments |
| 3 | `libcef.so` is not the Alloy build T1000 was made for |

## Try the viewer without an agent

`docs/examples/try-it.py` plays an agent. It needs Python, and T1000 must run with `--viewer`. The package puts it
into `/usr/share/doc/t1000/docs/examples/`.

```sh
python3 docs/examples/try-it.py https://example.com/
python3 docs/examples/try-it.py tour
```

The first opens the page and asks you for help with it. The second shows a question of a page, a login and,
if T1000 can record, a recording.

## Update and remove

Stop T1000 before an update: that closes all sessions. Agents that are open have to connect again
afterwards, in Claude Code with `/mcp` and in OpenCode with `/mcps`.

To remove T1000, stop it (`systemctl --user disable --now t1000` if systemd starts it), and remove the
package, or the directory and the two links. What it leaves in your home directory, you can delete:

| Where | What |
|---|---|
| `~/.local/share/t1000/recordings/` | Your recordings |
| `~/.config/t1000/` | Your configuration, if you wrote one |

Tell your agents, too: `claude mcp remove --scope user t1000`, and in OpenCode delete `t1000` from
`opencode.json`.
