# Al Dente

Al Dente is a native Vulkan renderer for Garfield Kart - Furious Racing. The idea is to eventually have the entire game rendered through Al Dente while Unity only handles the actual game, physics and audio.

For now this is a Linux project and is still very early in development (0.0.5). Windows support is something I would like to look at later. You still need the original game running and I would stick to offline races when testing this.

## Development progress

**Road to 0.1.0**

`██████████░░░░░░░░░░` 0.0.5 / 0.1.0

- [x] Native Vulkan renderer
- [x] Textures, materials and lighting
- [x] Live game synchronization
- [x] AI racers and dynamic objects
- [x] Automatic track loading and asset caching
- [ ] Independent input
- [ ] Main menu and HUD
- [ ] Complete Unity rendering replacement
- [ ] Visual parity
- [ ] Fully playable release

## What works so far

- Track geometry, textures, terrain, water and lighting.
- Live camera, player and AI racers, moving objects and experimental character animations.
- Automatic track switching and a local database so we don't have to decode the same meshes every race.
- A launcher, experimental input forwarding and a preview of the original menus and HUD.

## Installation

You need a legitimate Steam copy of the game, a working Vulkan driver and BepInEx 5 Mono for the game's architecture. Install [BepInEx](https://docs.bepinex.dev/articles/user_guide/installation/index.html) first and make sure it actually loads through Proton.

On Arch:

```sh
sudo pacman -S --needed base-devel cmake vulkan-headers vulkan-icd-loader glfw glm glslang mono python tk
python -m venv .venv
.venv/bin/python -m pip install -r tools/requirements.txt
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
GAME="$(python3 tools/find_game.py)" && \
  ./bridge/build.sh "$GAME" && \
  mkdir -p "$GAME/BepInEx/plugins" && \
  cp bridge/build/AlDente.Bridge.dll "$GAME/BepInEx/plugins/"
```

If the game isn't detected, set `GAME` to the actual game directory and run the bridge commands again. See [installation](docs/installation.md) for other distributions and troubleshooting.

## Running it

```sh
./launch.sh
```

Prepare the assets in the launcher and then select **Play Garfield Kart**. You only need to prepare the assets once (unless the game or decoder changes). The first run can take a while and the database can be several GB. Keep both windows open for now.

| Key | Action |
| --- | --- |
| F2 | Toggle culling |
| F3 | Switch between live and free camera |
| F4 | Hide/restore the original window (requires F6 and a recent keyed HUD) |
| F5 | Toggle Unity world rendering suppression |
| F6 | Toggle experimental input and UI |
| F10 | Exit Al Dente |
| F8 (in Garfield Kart) | Force a new capture |

F4, F5 and F6 are still experimental. Read [this](docs/interface.md) before trying them. We don't have fully independent input and UI yet, and there is still work to do on items, particles and getting the graphics to match the original game.

## Disk space

The `AlDenteExports/` folder in the game directory can get quite large. Close both programs and run `python3 tools/clean_exports.py` to see what can be removed. Add `--apply` to remove old captures (the two newest groups are kept). More info [here](docs/storage.md).

## Development

See [CONTRIBUTING.md](CONTRIBUTING.md) for tests and [architecture.md](docs/architecture.md) for how everything fits together.

This is an unofficial project. None of the actual game assets or third-party binaries are included. Please don't push your local game files, exports or caches to the repo.
