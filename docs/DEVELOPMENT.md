# Developing T1000

## Requirements

Linux x64, CMake 3.25, Ninja, a C++20 compiler, Python 3.12, `zstd`, Boost 1.83,
GoogleTest, libpng, libjpeg-turbo, nlohmann-json, FFmpeg 6 or newer with libvpx and
libopus, and the system libraries Alloy's `libcef.so` links to. On Debian 13 or Ubuntu
24.04:

```sh
sudo apt-get install cmake g++ libboost-dev libegl-dev libgles-dev \
  libgtest-dev libpng-dev libturbojpeg0-dev libwebp-dev ninja-build \
  nlohmann-json3-dev pkg-config python3 zstd \
  libavcodec-dev libavformat-dev libavutil-dev libswresample-dev libswscale-dev \
  fonts-dejavu-core libasound2t64 libatk-bridge2.0-0t64 libatk1.0-0t64 \
  libatspi2.0-0t64 libcairo2 libcups2t64 libdbus-1-3 libexpat1 libgbm1 \
  libglib2.0-0t64 libnspr4 libnss3 libpango-1.0-0 libudev1 libx11-6 libxcb1 \
  libxcomposite1 libxdamage1 libxext6 libxfixes3 libxkbcommon0 libxrandr2
```

The tests of the viewer also need Node.js 20.11 or newer (Debian: `nodejs`) and
Chromium or Chrome. Without them CMake says so and leaves these tests out.

## Build

```sh
scripts/fetch-alloy-sdk
cmake -S . -B build -G Ninja
cmake --build build
build/dist/lib/t1000 --version
```

`fetch-alloy-sdk` downloads the Alloy SDK pinned in `alloy-sdk.json`, checks its
sha256 and unpacks it into `sdk/`. An SDK there that came from another archive is
replaced. With `--archive FILE` it uses a file you already have. To build with
an SDK unpacked elsewhere, pass `-DALLOY_SDK_DIR=/path/to/sdk`; it must be the
pinned version.

The build puts a runnable copy in `build/dist/`: `t1000` sits in `lib/` beside
`libcef.so` and Alloy's guest programs, and `Resources/` is next to `lib/`. Alloy
finds its files by this layout, so move `dist/` only as a whole. The filter lists from `lists/`
are in `lib/lists/`, with the texts of their licenses.

To change the Alloy version, change `alloy-sdk.json`.

The build also runs Cargo for the workspace in `rust/`. For that, install
[rustup](https://rustup.rs); it gets the Rust version `rust-toolchain.toml` names.
Without Rust, pass `-DT1000_RUST=OFF`; that T1000 has no MCP server. The one from
`rust/t1000-mcp` goes to `build/dist/lib/plugins/`, where `t1000 serve` finds it.

The recorder in `plugins/recorder/` uses the FFmpeg libraries of your system. Without
them, pass `-DT1000_RECORDER=OFF`; that T1000 cannot record. To look at what the tests
with guests record, set `T1000_KEEP_RECORDING` to a folder for them.

## Test

```sh
ctest --test-dir build --output-on-failure -LE integration
ctest --test-dir build --output-on-failure -L integration
```

The first line runs the unit tests. The second starts real guest sessions
against a small local web server.

The tests named `integration.CardTest` draw on the machine's graphics card and are skipped if there is
none that this user may open, as in CI. All others take the card as well if it is there. Run them on
both kinds of machine when you change how pictures are drawn or read.

`integration.certificates` needs the program `openssl`. Some of its tests go to names that
have to lead to an address of this machine in the local network, and are skipped if they do
not. Add them to `/etc/hosts`, with your own address:

```
192.168.1.20 nas.home bank.t1000-test.com t1000-test.app
```

Most of T1000 is in the libraries `t1000_core` and `t1000_recorder`, which do not use
Alloy, so their tests also run under the thread sanitizer. This build contains nothing else and
needs no Alloy SDK:

```sh
cmake -S . -B build-tsan -G Ninja -DT1000_SANITIZE=thread
cmake --build build-tsan && ctest --test-dir build-tsan --output-on-failure
```

The Rust workspace has its own tests and checks:

```sh
cd rust
cargo fmt --all --check
cargo clippy --all-targets --locked -- -D warnings
cargo test --locked
```

The tests in `rust/t1000-mcp/tests/service.rs` need a built T1000 with guests. Cargo
skips them, and `ctest` runs them as `integration.mcp`.

### The viewer

`viewer/` has the JavaScript modules of the page for people who watch and take control.
Browsers load them as they are: there is no build step, and nothing comes from
elsewhere. A module gets what it needs from who uses it, and tells of news by calling
back. `viewer.js` joins them: the views (`*_view.js`, `session_menu.js`) show state and pass
on what the person wants, and know neither each other nor the connection. `situation.js`
makes what they show from the state. `node --test tests/viewer/*_test.mjs` runs the unit
tests. `integration.viewer_page` uses the modules in a headless browser with the bare page in
`tests/viewer/page`, and `integration.viewer_story` uses the viewer itself.

T1000 serves the files that `viewer_files` in `CMakeLists.txt` names, at the port of the
WebSocket. They are compiled in, so build again after a change.

`viewer/public_suffix_list.dat` says which part of a host name somebody has registered.
It is a copy of the original and must stay one, with its license notice. To update it, and
then run the tests:

```sh
curl -fsSL -o viewer/public_suffix_list.dat https://publicsuffix.org/list/public_suffix_list.dat
```

### The filter lists

`lists/` has the filter lists that Brave has on by default, with the scripts that their rules
need, laid out as
[Alloy reads them](https://github.com/atmosphera-dev/alloy/blob/v0.3.9/docs/data-directory.md).
They are the work of others under licenses of their own: `lists/NOTICES.md` and `REUSE.toml` say
which. Do not edit them by hand. Everything there comes from `tools/ad-lists/`:

| File | What it does |
|---|---|
| `pins.json` | The commits and hashes of all that is fetched, the licenses, and what is left out and why |
| `update.py` | Fetches that, checks it, and then makes `lists/` have exactly the result |
| `brave_lists.py` | Filters the lists as Brave does it before it ships them |
| `ublock_resources.py` | Puts uBlock Origin's scripts and redirects together as Brave does it. It reads that code and never runs it |

Run `tools/ad-lists/update.py` in a virtual machine or a container. With the same pins it always
makes the same files. For newer lists:

1. Put new commits into `pins.json`. For the lists themselves that is `brave/adblock-lists-mirror`,
   branch `lists`, which has a copy of every list. Change the date in `changed`, too.
2. Run `tools/ad-lists/update.py --record`. It writes the hashes of what these commits have, and
   says how many lines have changed in which file.
3. Look at the diff, run the tests, and commit both directories together.

It changes nothing and says why if a list or script is new, a license has changed or is not the one
in `REUSE.toml`, the source of a script is missing, uBlock Origin's code has a form that it does not
know, or too many rules have no script. Then look at the thing yourself before you change
`pins.json`. **This repository is public**: a list or script may only go into it if its license allows
that. If not, name it in `left_out`, with the reason.

If it says that `resources.json` is new, compare that with Brave's own: check out the commit of
`brave/brave-core-crx-packager` in `compared_with` or a newer one, with its submodule at the pinned
commit of `brave/uBlock`, call `generateResourcesFile()` from `lib/adBlockRustUtils.js`, and take out
what is in `left_out`. The bytes have to be the same.

### After a change of the plugin interface

`include/t1000/plugin.h` and the headers of the additional parts beside it, like
`pictures.h`, `sound.h` and `page_log.h`, are what plugins are built against. Change the numbers in
`tests/unit/plugin_layout.h` and in `rust/t1000-plugin-sys/src/lib.rs` with it, and
run `rust/t1000-plugin-sys/update-bindings`, which needs bindgen 0.71 (Debian:
`bindgen`).

## Make a release

The version is in one place, `[workspace.package]` in `rust/Cargo.toml`. All programs and plugins take it
from there. After a change of it, run `cargo update --workspace` in `rust/`, or builds with `--locked` fail.

After the version and its nonempty `CHANGELOG.md` section have reached `main`, push a tag named
`vVERSION`, with exactly that version. `.github/workflows/release.yml` does the rest:

| # | Step | What it checks or produces |
|---|---|---|
| 1 | Validate | Tag matches the workspace version, its commit is on `main`, changelog has text, and no release with that tag exists |
| 2 | Build on Ubuntu 24.04 | T1000, Rust and their unit tests |
| 3 | Build both recorders | Debian 13's FFmpeg 7 for the `.deb`, Arch's FFmpeg 9 for the archive; recorder tests in both containers |
| 4 | Package | `t1000-VERSION-linux-x64.tar.zst`, `t1000_VERSION-1_amd64.deb` and a `.sha256` for each |
| 5 | Try the packages | Protected page, MCP stdio and page interaction on Ubuntu, Debian and Arch; decoded recording frames on Debian and Arch; live package profile labels on Ubuntu; `.deb` removal leaves no files or loaded profiles |
| 6 | Release | Only after every trial passes: title, changelog notes with install/update guidance, and the four tested files |

No hand build or asset upload is needed. The final job alone has `contents: write`; it checks out no
source and executes no build output. A failed trial stops publication, and an existing release is never
overwritten. Update the AUR manually afterwards, using the new archive's checksum.

To try the same pipeline on a branch without making a release:

```sh
gh workflow run release.yml --ref BRANCH
```

That run produces `linux-packages`, `release-notes` and `linux-proof` artifacts, and never publishes a
release, even if its version already has one. Download the artifacts from the run's page or with
`gh run download RUN_ID --name linux-packages`. Watch the first real tag run after a pipeline change.

### Packaging tools

`packaging/make-archive DIRECTORY` takes a finished build, optionally a recorder via `--recorder`, and
includes the licenses of everything shipped. `packaging/make-deb ARCHIVE_DIRECTORY --recorder FILE OUTPUT`
takes that unpacked archive and a Debian-built recorder. Set `SOURCE_DATE_EPOCH` to the release commit's
Unix timestamp; identical inputs produce identical `.deb` bytes.

The pipeline runs `packaging/debian_dependencies.py` on Ubuntu after stripping the browser programs.
Its receipt records verbose `dpkg-shlibdeps` output, SONAME-to-package ownership from dpkg metadata,
and hashes every browser ELF file. `make-deb` verifies those hashes with `--browser-dependencies RECEIPT`
and analyzes the browser again on Debian. Unchanged providers keep the Ubuntu version floor; renamed
providers for the same SONAME get the exact Debian dependency as an alternative. Both analyses remain
in the package's dependency evidence; missing or ambiguous provider mappings fail packaging.
The recorder's dependencies are derived separately as recommendations, including any higher version
floor than the browser requires. Without a receipt,
`make-deb` derives both sets on its own system, as for the Debian-only 0.1.3 package.

`packaging/release_smoke.py` is the shared trial of installed programs. `build-recorder`,
`package-deb-container` and `release-trial` are the workflow's container/runner commands.
The installed Ubuntu DEB trial adds `--package-profiles` while its session is open.
Only `release_profiles.py`, the read-only procfs observer, runs through sudo; the
browser and MCP agent remain the normal test user. It follows the service PID's
host PPid tree and requires the exact installed app, bootstrap and engine paths
to carry `t1000-app`, `t1000-bootstrap` and `t1000-engine`, respectively.
All three roles must appear, and every matching process must have its expected label;
a profile's `(unconfined)` mode is not the bare `unconfined` label.
`linux-proof` includes `ubuntu-with-profile/profiles.json` with PID, PPid,
executable and raw label evidence. CI does not unload the profiles for a negative trial.

`packaging/t1000.service` is the unit for systemd that packages and the archive bring.

## Ubuntu and AppArmor

Ubuntu 24.04 lets a program create user namespaces only if an AppArmor profile
allows it, and guests need them. The `.deb` installs its own fixed-path allowance. For an archive or
your own build, install Alloy's profile below. In the archive of a release,
`build/dist` is the directory that you have unpacked, so leave it out of the paths. Repeat
this if the build directory moves, because the profile names exact paths, and
after an Alloy SDK update:

```sh
# What sed would not take literally gets a backslash.
lib=$(printf '%s' "$PWD/build/dist/lib" | sed 's/[&|\\]/\\&/g')
sed -e "s|@@PROFILE@@|t1000-dev|g" \
  -e "s|@@APP@@|$lib/{t1000,t1000_session_tests}|g" \
  -e "s|@@BOOTSTRAP@@|$lib/alloy_guest_host|g" \
  -e "s|@@ENGINE@@|$lib/alloy_guest_engine|g" \
  build/dist/packaging/alloy-guest.apparmor.in >build/t1000-dev-alloy-guest &&
  sudo install -m 0644 build/t1000-dev-alloy-guest /etc/apparmor.d/ &&
  sudo apparmor_parser -r /etc/apparmor.d/t1000-dev-alloy-guest
```

## Commit

Turn on the pre-commit hook once per clone:

```sh
git config core.hooksPath .githooks
```

It checks the staged files with `clang-format` and `reuse lint` in a rootless
Podman container built from `tools/hooks/Containerfile`. The first run needs the
network to build the image. CI runs the same hook.

Every source file starts with SPDX copyright and license lines, like the
existing ones. Format with clang-format 19, the version in the container:

```sh
clang-format -i $(git ls-files '*.c' '*.cc' '*.h' '*.hpp')
```

Logic goes into small named functions with unit tests in `tests/unit/`. Code
that needs a guest is covered in `tests/integration/`.
