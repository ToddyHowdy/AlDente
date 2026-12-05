#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
if [[ $# -gt 1 ]]; then echo "Usage: $0 [/path/to/Garfield Kart]" >&2; exit 2; fi
if [[ $# == 0 ]]; then
  root=$(python3 ../tools/find_game.py)
else
  root=$(realpath "$1")
fi
if [[ ! -d "$root/BepInEx/core" ]]; then echo 'BepInEx 5 must be installed first.' >&2; exit 1; fi
if [[ ! -f "$root/BepInEx/core/0Harmony.dll" ]]; then echo 'BepInEx HarmonyX (0Harmony.dll) is required.' >&2; exit 1; fi
managed=''
for candidate in "$root"/*_Data/Managed; do
  if [[ -f "$candidate/UnityEngine.CoreModule.dll" ]]; then managed="$candidate"; break; fi
done
if [[ -z "$managed" ]]; then echo 'Unity Managed directory not found.' >&2; exit 1; fi
refs=("-r:$root/BepInEx/core/0Harmony.dll" "-r:$root/BepInEx/core/BepInEx.dll" "-r:$managed/UnityEngine.CoreModule.dll")
for module in UnityEngine UnityEngine.InputLegacyModule UnityEngine.InputModule UnityEngine.ScreenCaptureModule; do
  if [[ -f "$managed/$module.dll" ]]; then refs+=("-r:$managed/$module.dll"); fi
done
mkdir -p build
"${MCS:-mcs}" -langversion:6 -target:library -optimize+ -out:build/AlDente.Bridge.dll "${refs[@]}" Plugin.cs SceneExporter.cs GeometryManifest.cs MaterialCapture.cs LightingCapture.cs LiveLink.cs DynamicObjects.cs SkinStream.cs SessionCapture.cs RenderTakeover.cs ForwardedInput.cs UiCapture.cs
printf 'Built %s\nInstall: cp "%s" "%s/BepInEx/plugins/"\n' "$PWD/build/AlDente.Bridge.dll" "$PWD/build/AlDente.Bridge.dll" "$root"
