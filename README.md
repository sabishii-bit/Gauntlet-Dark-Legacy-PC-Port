# Gauntlet Dark Legacy

[![Discord](https://img.shields.io/badge/Discord-join%20the%20server-5865F2?logo=discord&logoColor=white)](https://discord.gg/vyZM7jwGg)
[![Listed on PlayPorted](https://playported.com/badge.svg)](https://playported.com/ports/641-gauntlet-dark-legacy/)

This project is a PC port and engine re-design of *Gauntlet Dark Legacy* that optionally
bundles expansionary content from the N64 and Dreamcast ports of *Gauntlet Legends*.
You're able to play and experience the content of all three different games off of this new engine,
provided you supply the assets in installation, but only the GameCube copy of Dark Legacy is required
for the base experience.

This project is currently in beta and is receiving ongoing support for new features. You can play online with friends on rollback netcode, and there's no requirements for port forwarding or changing your router settings. Simply host a match and provide the generated connection code to your friends.

Additionally, this project introduces a new Developer/Debug Console, so if there's something you want to test/verify in-game, you can access the menu and list of commands by opening it with the tilde key (`~`) and typing `help` for the list of commands.

If you experience any other issues, please come to the Discord and someone may be able to help resolve.

## Requirements

- The Rev 1 USA GameCube disc (`GUNE5D`) as `.iso`, `.gcm` or `.ciso`. NKit, RVZ,
  GCZ and WIA images are not accepted.
- For the N64 expansion: the USA *Gauntlet Legends* cartridge dump, as `.z64`,
  `.v64` or `.n64`.
- For the Dreamcast expansion: the USA *Gauntlet Legends* GD-ROM dump, as
  `.gdi` or `.cue` with its track files. CDI and CHD images are not accepted.
- Windows 10 or 11, or Linux with glibc 2.39 or newer (such as Ubuntu 24.04 or newer,
  or SteamOS 3.7 or newer on the Steam Deck), on x86-64.
- A graphics driver with Vulkan 1.3, or OpenGL 3.3 as a fallback.

## Install and Play

1. Download the launcher for your system from
   [Releases](https://github.com/sabishii-bit/Gauntlet-Dark-Legacy-PC-Port/releases):
   `GauntletDarkLegacy-<version>-windows-x64-launcher.exe`, or
   `GauntletDarkLegacy-<version>-linux-x64-launcher.tar.gz` and extract the
   program inside.
2. Open it and choose your disc image, the expansion dumps if you have them,
   and a game folder (default: `Games/Gauntlet Dark Legacy` in your home
   folder).
3. Click **Install**, then **Play**.

The launcher keeps a copy of itself in the game folder,
`GauntletDarkLegacy-Launcher.exe` (or `GauntletDarkLegacy-Launcher` on Linux).
Open it later to play, update, and add, check or remove expansions.

## Updates

Automatic updates are on by default: the launcher applies a new release when
it opens, and also when you start `gauntlet.exe` (`gauntlet` on Linux)
directly.

To update by hand, or with automatic updates off, open the launcher. When it
offers a new version, choose **What's new**, then **Update**.

## Build from source

`setup.py` installs any missing requirements: Visual Studio 2022 C++ build tools, CMake
3.30 or newer, Ninja and vcpkg on Windows; GCC 14 or newer, or Clang 17 or
newer, CMake, Ninja, vcpkg and the development packages through apt, dnf or
pacman on Linux. `--launcher` adds the Rust toolchain, which online play and
the launcher need, and the launcher's window packages. It then makes a Debug
build; `--no-build` skips it.

On Ubuntu 24.04, first install CMake 3.30 or newer (Ubuntu's is 3.28;
Kitware's APT repository has it), and run `export CXX=g++-14`, because the
default compiler is GCC 13.

```sh
git clone https://github.com/sabishii-bit/Gauntlet-Dark-Legacy-PC-Port.git
cd Gauntlet-Dark-Legacy-PC-Port
python scripts/setup.py --launcher
```

### Install from source

To install the game from your own build, expansions included, build the launcher:

```sh
python scripts/launcher.py package
```

It builds the release game, with online play, and the launcher, and writes
`build/launcher/package/GauntletDarkLegacy-<version>-windows-x64.exe`
(`GauntletDarkLegacy-<version>-linux-x64` on Linux). Open it and install as in
[Install and Play](#install-and-play).

### Run from the source tree

Put the game data in place as described in [assets/README.md](assets/README.md),
then build and run the Release preset:

```sh
python scripts/build.py --run
```

Builds go to `build/<preset>/bin/`. The presets are in `CMakePresets.json`;
`python scripts/build.py --help` lists the options.

For online play, configure the Release preset once with netplay on. Later
`build.py --run` builds keep the setting. On Linux, use `linux-ninja-release`:

```sh
python scripts/devenv.py -- cmake --preset windows-ninja-release -DGDL_ENABLE_NETPLAY=ON
```

To use the expansions, extract them into `assets/`:

```sh
python scripts/assets/n64_legends.py "<rom>.z64" --output assets/n64/extracted
python scripts/assets/dreamcast_legends.py "<disc>.cue" --output assets/dreamcast/extracted
```

`dreamcast_legends.py` reads `.cue` dumps only; `scripts/launcher.py extract`
also reads `.gdi`.

## Tests

```sh
python scripts/build.py --test
python -m unittest discover -s tests/scripts
python scripts/launcher.py check
```

## Report a bug

Open an [issue](https://github.com/sabishii-bit/Gauntlet-Dark-Legacy-PC-Port/issues)
with your version, OS and steps to reproduce it. Please do not upload game
assets.
