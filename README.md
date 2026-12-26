# Qartridge

A simple but functional Qt-based game launcher

tracks release repositories, detects updates, and downloads/installs tarballs or
standalone executables.

## Features:

- Manage Native, Steam, GOG and Libretro games
- Setup envvars and pre/post exec commands
- Non-heavy UI, just native Qt
- Import games from your library (Steam, GOG account, RetroArch)
- Download and launch GOG games using `c-gogdl` on Linux, with `heroic-gogdl` as fallback and default on Windows/macOS (downloaded automatically if missing)
- SteamGriDB integration

## Requirements:

- [`Qt6`](https://github.com/qt/qtbase)
- [`CMake`](https://cmake.org/) (build only)

## Build

<details>

```sh
git clone https://github.com/ItsZariep/qartridge
cd qartridge
```

```sh
cmake -B build
cmake --build build
```
</details>