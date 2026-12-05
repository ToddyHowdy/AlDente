#!/usr/bin/env python3
"""Find a unique BepInEx-enabled Garfield Kart Steam installation."""
from pathlib import Path
import re
import sys

home = Path.home()
roots = {home / '.local/share/Steam', home / '.steam/steam',
         home / '.var/app/com.valvesoftware.Steam/.local/share/Steam'}
for root in list(roots):
    config = root / 'steamapps/libraryfolders.vdf'
    if config.is_file():
        for value in re.findall(r'"path"\s*"([^"\n]+)"', config.read_text(errors='replace')):
            roots.add(Path(value.replace('\\\\', '\\')))
found = {p.resolve() for root in roots for p in (root / 'steamapps/common').glob('*')
         if 'garfield' in p.name.lower() and 'kart' in p.name.lower()
         and (p / 'BepInEx/core/BepInEx.dll').is_file()}
if len(found) != 1:
    sys.exit('Could not identify one BepInEx-enabled Garfield Kart installation. Pass its path explicitly. ' + ', '.join(map(str, sorted(found))))
print(next(iter(found)))
