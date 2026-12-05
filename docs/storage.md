# Local storage

Al Dente generates quite a lot of files, some of which can get fairly large. None of these should end up on GitHub.

| Location | Contents |
| --- | --- |
| Game directory / `AlDenteExports/` | Captures, recovered geometry, textures, lightmaps, reports, session files |
| `$XDG_CACHE_HOME/aldente/assets.sqlite3` | Prepared per-mesh database (plus possible WAL/SHM files) |
| `$XDG_CACHE_HOME/aldente/geometry/` | Older bounded candidate-set geometry cache |
| Project `build/`, `bridge/build/`, `.venv/` | Local build output and Python environment |

If you haven't set `XDG_CACHE_HOME`, the cache is in `~/.cache`. The database can be several GB and can be rebuilt through the launcher. You can delete old exports without having to prepare the meshes again.

## Clean old captures

Make sure **both Garfield Kart and Al Dente are closed** (including any manually started viewer or recovery process). Then run this in the project directory:

```sh
python3 tools/clean_exports.py          # preview only
python3 tools/clean_exports.py --apply  # retain the newest two capture groups
```

If you want to get rid of all recognized capture groups, use `--keep 0 --apply`. For a custom directory use `--game PATH` or `--exports PATH`. Run the same command without `--apply` first to see what it will remove.

The script groups captures and recovered files by their timestamped basename (including the shared texture directory). It leaves unknown files and directories and symlinks alone and refuses to run with an active supervisor lock or fresh lease. It can't reliably tell if you started the game or viewer manually, which is why both need to be closed. It also leaves session control directories and custom outputs elsewhere alone. The size it reports is the logical file size, not necessarily the actual disk space you get back.

There is no automatic export cleanup yet, so the folder will keep growing. Old captures are nice for debugging but there is no real need to keep all of them. If you have custom recovery outputs that use those textures, back them up before cleaning.

## Clear the prepared cache

Close the game, renderer and launcher first. You can use **Rebuild cache** in the launcher if you just want to prepare everything again. To free disk space, remove only the Al Dente cache directory under your cache root. You'll need to prepare the assets again next time. Don't delete the Steam game data or your entire system cache.
