# Developing T1000

## Requirements

Linux x64, CMake 3.25, Ninja, a C++20 compiler, Python 3.12, `zstd`, GoogleTest
and the system libraries Alloy's `libcef.so` links to. On Debian 13 or Ubuntu
24.04:

```sh
sudo apt-get install cmake g++ libgtest-dev ninja-build python3 zstd \
  fonts-dejavu-core libasound2t64 libatk-bridge2.0-0t64 libatk1.0-0t64 \
  libatspi2.0-0t64 libcairo2 libcups2t64 libdbus-1-3 libexpat1 libgbm1 \
  libglib2.0-0t64 libnspr4 libnss3 libpango-1.0-0 libudev1 libx11-6 libxcb1 \
  libxcomposite1 libxdamage1 libxext6 libxfixes3 libxkbcommon0 libxrandr2
```

## Build

```sh
scripts/fetch-alloy-sdk
cmake -S . -B build -G Ninja
cmake --build build
build/dist/lib/t1000 --version
```

`fetch-alloy-sdk` downloads the Alloy SDK pinned in `alloy-sdk.json`, checks its
sha256 and unpacks it into `sdk/`. With `--archive FILE` it uses a file you
already have. To build with an SDK unpacked elsewhere, pass
`-DALLOY_SDK_DIR=/path/to/sdk`; it must be the pinned version.

The build puts a runnable copy in `build/dist/`: `t1000` sits in `lib/` beside
`libcef.so` and Alloy's guest programs, and `Resources/` is next to `lib/`. Alloy
finds its files by this layout, so move `dist/` only as a whole.

To change the Alloy version, change `alloy-sdk.json`.

## Test

```sh
ctest --test-dir build --output-on-failure
```

## Commit

Turn on the pre-commit hook once per clone:

```sh
git config core.hooksPath .githooks
```

It checks the staged files with `clang-format` and `reuse lint` in a rootless
Podman container built from `tools/hooks/Containerfile`. The first run needs the
network to build the image.

Every source file starts with SPDX copyright and license lines, like the
existing ones. Format with clang-format 19, the version in the container:

```sh
clang-format -i $(git ls-files '*.cc' '*.h')
```

Logic goes into small named functions with unit tests in `tests/unit/`.
