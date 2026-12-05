# Installation and troubleshooting

For now Al Dente is Linux only. Garfield Kart runs through Proton and Al Dente runs in its own native Vulkan window. You need a legitimate installed copy of the game. Nothing here replaces the game executable, and I would test offline.

## Dependencies

To build the viewer you need C++20, CMake 3.20+, a Vulkan loader and driver, Vulkan headers, GLFW 3.3+, GLM and `glslangValidator`. The bridge uses Mono (`mcs`) and builds against the Unity and BepInEx 5 Mono assemblies from your install. Recovery needs Python 3.10+ and the packages in `tools/requirements.txt`. The launcher also needs Tk.

The [README](../README.md) has the commands for Arch. For Debian/Ubuntu the equivalent packages include `build-essential`, `cmake`,
`libvulkan-dev`, `libglfw3-dev`, `libglm-dev`, `glslang-tools`, `mono-devel`,
`python3`, `python3-venv`, and `python3-tk`. Install the Vulkan runtime for your GPU separately and check that your distro has recent enough versions of the packages.

Install BepInEx 5 Mono using its upstream instructions. Under Proton you may
need a DLL override (e.g. `WINEDLLOVERRIDES="winhttp=n,b" %command%` in Steam
launch options for a winhttp-based BepInEx installation). Make sure you actually have the BepInEx log and plugins directory before trying to build the bridge. This is a Mono bridge, not BepInEx 6/IL2CPP.

The game is detected using common Steam library paths and their libraryfolders config. If it gets the wrong directory, set `GAME` yourself or use Browse in the launcher. `tools/session.py --game PATH` supports explicit paths as well.

## If you don't want to use the GUI

After building both components and creating the Python environment:

```sh
.venv/bin/python tools/session.py --game "$GAME"
```

Open the original game through Steam. To pass viewer options, append `--`
followed by those options (e.g. `-- --vsync`). To use a nondefault bridge
`Export/OutputFolder`, supply `--exports PATH` matching it. GUI mode currently
uses the default exports folder.

## Capturing a race manually

Start the game and enter an offline race, then press F8 in the original window.
Keep the game in that race. From the project directory:

```sh
CAPTURE="$(ls -t "$GAME"/AlDenteExports/*.ald.meshes.tsv | head -n1)"
CAPTURE="${CAPTURE%.meshes.tsv}"
.venv/bin/python tools/recover.py "$GAME" "$CAPTURE"
./build/aldente "${CAPTURE%.ald}.recovered.ald" --live
```

If you changed the export folder, use that path instead. Don't run two live viewers at once as they need the same UDP port.

## If something isn't working

- **No bridge log:** confirm BepInEx starts under Proton, `AlDente.Bridge.dll`
  is in the correct plugins folder, and the game was restarted after copying it.
- **No viewer:** check the CMake build finished, the `.venv` is present and the
  Vulkan driver works. `./build/aldente --demo` exercises the native renderer
  without any game assets.
- **Slow loading:** prepare the mesh database in the launcher. Texture and
  lightmap readback and GPU uploads still happen per capture.
- **Frozen camera/input:** release F4/F5, use the normal dual-window mode, and
  consult [interface](interface.md) and [takeover fix](takeover-fix.md).
- **Growing exports:** see [storage](storage.md). Cleanup is offline and opt-in.

## Uninstalling

Close both windows first. Remove only `AlDente.Bridge.dll` from the game's
`BepInEx/plugins/` directory. Remove the Al Dente config file if desired
(`BepInEx/config/aldente.render.bridge.cfg`). Leave BepInEx and other plugins
installed if you use them. The generated export/cache folders can be deleted
as described in [storage](storage.md). No game executable is replaced.
