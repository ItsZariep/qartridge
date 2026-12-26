# Qartridge

A simple but functional Qt-based game launcher

tracks release repositories, detects updates, and downloads/installs tarballs or
standalone executables.

## Features:

- Manage Native, Wine, Steam, Epic GOG and Libretro games
- Setup envvars and pre/post exec commands
- Non-heavy UI, just native Qt with classic UI
- SteamGriDB integration

## Requirements:

- Download and launch GOG games using `c-gogdl` on Linux, with `heroic-gogdl` as fallback and default on Windows/macOS (downloaded automatically if missing)

### Mandatory

- [`Qt6`](https://github.com/qt/qtbase)
- [`CMake`](https://cmake.org/) (build only)

### Optional (in-runtime)

- [`SDL3`](https://github.com/libsdl-org/SDL) (controller support)
- [`gogdl`](https://github.com/asb/gogdl)/[`c-gogdl`](https://github.com/javiercplus/c-gogdl) (GOG  support)
- [`legendary`](https://github.com/RareDevs/legendary/) (Epic support)
- [`Steam`](https://steampowered.com/) (Steam support)
- [`RetroArch`](http://www.libretro.com/) (Libretro support)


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