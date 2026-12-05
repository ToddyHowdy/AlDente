# Persistent sessions (0.0.5)

Having to close Al Dente, press F8 and run recovery again every time you want to change tracks gets old quite quickly. The point of 0.0.5 is to keep the same GLFW window and process running for the whole session. For now the Vulkan device, scene buffers, textures and receivers are rebuilt per scene, and we don't reuse scene resources or tokens. Loading/waiting/errors show up in the title rather than a proper loading screen.

## Usage

If you don't want to use the GUI, start `tools/session.py` from the virtual environment. It finds the game, opens the viewer and waits for the 0.0.5 bridge. You can start it before or after starting Garfield Kart through Steam. Keep the game focused unless you are testing the experimental input forwarding.

```sh
.venv/bin/python tools/session.py
.venv/bin/python tools/session.py --game /path/to/game --exports /path/to/exports -- --vsync
.venv/bin/python tools/session.py --no-cache -- --no-live-skins
```

`--exports` must match the bridge's configured `OutputFolder`. If a custom UDP port is configured, pass `-- --live-port PORT`. Only one launcher should control an export folder at a time. F8 forces capture, even if scene detection missed a change. Static and manual live viewing are unchanged. Don't run a second live viewer concurrently (the UDP ports are exclusive).

## Detecting a new race

The bridge polls the loaded Unity scene handles, active scene and `Player(Clone)` instance ID four times per second while a launcher lease is active. The default settle delay is three seconds (config `Session/SettleSeconds`). The delay is there so we don't capture a bunch of temporary loading scenes. We need a perspective camera before automatically capturing a scene. UI-only scenes and orthographic cameras aren't supported by this capture path yet. Same-scene restarts that preserve all registered objects can keep using the existing live capture; replacement of the player root or loaded scenes triggers a new one. Other in-place object replacements may require F8.

The capture itself still runs on Unity's main thread, so the game can freeze for a bit while saving geometry and textures. Recovery happens in a separate process. If you change tracks while recovery is running, the newer scene cancels the old job. The viewer stays responsive while waiting, but GPU initialization can block the window briefly. Closing the game normally publishes a waiting state; crashes are detected via an expired heartbeat (90 seconds to accommodate slow captures). A new game instance can reconnect to the active launcher. Closing the viewer or Ctrl+C releases the request and terminates recovery.

## Disk protocol

All paths below are relative to the configured export folder:

- `.session/request.txt`: a 32-character GUID, atomically replaced by the launcher every two seconds. The bridge considers a lease expired after 15 seconds. Manual capture still works without a lease.
- `.session/<guid>/heartbeat`: periodically updated by the bridge.
- `.session/<guid>/00000001.event`: immutable, atomically published two-line record. First line: `loading`, `capture`, `error` or `waiting`. Second line: scene label, completed base `.ald` basename, error message or waiting label. A capture event is published only after geometry and live/animation sidecars have been written. The counter increases per session, including after a game restart.
- `.session/<guid>/viewer.txt`: launcher-owned atomic two-line state, with `ready` plus the absolute recovered capture path, or `loading`, `waiting`, `error` plus a label. The native viewer polls it at 10 Hz. A changed record invalidates old GPU/UDP state. Failed scene loads don't close session mode; the next capture can recover.

No network control commands or remote listeners are added. Existing localhost UDP camera/object/skin protocols and capture token validation are unchanged.

## The old geometry cache

The launcher passes `--cache-dir` to recovery by default. Decoded mesh candidates are stored in NumPy `.npz` files without pickle under `$XDG_CACHE_HOME/aldente/geometry` (default `~/.cache/aldente/geometry`). A key includes the requested mesh names, bundle paths/sizes/modification times, UnityPy version and the decoder source hash. The cache is bounded to approximately 768 MiB; oversized candidate sets are skipped. Entries with scan errors are never saved. A cache miss or corrupt entry falls back to normal bundle scanning. Every scene still gets new transforms, material assignments, texture captures, object/skin IDs and a fresh live token. This only caches mesh candidates, not an entire GPU-ready track. Delete the cache directory or use `--no-cache` to force normal recovery.

Old captures and textures still sit in the export folder and can take up quite a bit of space. Close the game and launcher and use the [cleanup script](storage.md) every now and then. None of these files should be on GitHub. Experimental menu/HUD compositing and input forwarding are documented in [interface](interface.md); native UI rendering, new object spawning and exact in-place restart detection remain future work.

## The launcher and the new asset database

Run `./launch.sh` to open the GUI (built with Tk). Install `tk` on Arch if needed. The launcher detects the existing BepInEx installation, checks preparation progress, starts the session and opens Steam using the local app manifest. Start renderer only avoids the Steam launch. Stop sends SIGINT to the current child.

`tools/asset_database.py GAME` prepares all discovered mesh assets once, independently per bundle, into `$XDG_CACHE_HOME/aldente/assets.sqlite3` (default `~/.cache/aldente/assets.sqlite3`). `--status` reports preparation progress and disk use; `--force` re-decodes all bundles. The database uses SQLite transactions and an index over mesh names; uncompressed NumPy blobs contain original decoded geometry. Unlike the old cache, it doesn't key everything off a whole set of requested mesh names. We can reuse individual meshes in different races. Changed bundle size/mtime or decoder/UnityPy version invalidates the corresponding entries. Failed assets are recorded; lookup falls back to original scanning for affected bundles. Once the database is properly prepared, recovery can skip UnityPy decompression, although we still check the bundle headers during discovery. Everything is prepared from your local install; no game assets are included.

I would rather use a bit more disk space than decode the same files over and over. The database can be several GB and doesn't have the old 768 MiB limit. To reclaim its space close the game and launcher, then remove `assets.sqlite3` and its `-wal`/`-shm` sidecars if present. The old cache and manual fallback remain supported.

This doesn't make track loading instant. We still read textures and lightmaps back from Unity, and rebuild runtime transforms, IDs, capture files and GPU resources for every scene. Preparing textures on disk, keeping GPU resources across tracks and caching Vulkan pipelines are things I want to look at later.
