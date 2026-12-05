# Lighting (0.0.2)

Instead of trying to guess which textures from the lighting bundle go with which mesh, we can get that information straight from `LightmapSettings.lightmaps` in Unity. The bridge records each diffuse renderer's baked atlas and UV transform, reads the atlas through an RGBAHalf render target, and exports a compact linear irradiance preview. It also captures the sun direction, colour and intensity, and ambient colours. Skybox ambient is approximated by three samples of the ambient probe.

## Rendering

- Baked static surfaces use the original atlas's colour illumination instead of the old hardcoded directional light. It is still just an approximation of the baked lighting, not the actual shading equation used by the game.
- Everything else uses the captured sun and hemisphere ambient gradient. There are no dynamic shadow maps yet.
- Sky, water and waterfalls retain their existing specialized shader paths.
- Combined meshes use recovered UV1 (Unity `Mesh.uv2`) in atlas space. Nonbatched meshes apply their renderer's lightmap scale/offset. Conflicting atlas mappings, absent UVs or missing textures fall back without removing the ordinary material.
- There was no need to change ALDENTE1 or the base texture format. The main rendering cost is the extra UV buffer and one lightmap sample per lightmapped fragment.

## Testing without the new lighting

```
./build/aldente "$CAPTURE" --legacy-lighting
./build/aldente "$CAPTURE" --no-lightmaps
```

`$CAPTURE` should point to a recovered `.ald` file. The first command turns off both lighting changes. The second keeps the sun and ambient lighting but turns off lightmaps. Old captures still work, but you need a fresh capture from the updated bridge and recovery to get baked lighting.

## What still needs work

The bridge logs atlas count, names, GPU texture format, and HDR/RGBM detection. The merger logs assigned baked triangles and recovered UV counts. The viewer tells us how many triangles have loaded atlases and in-range UVs, but that doesn't mean the mapping actually looks right. If surfaces become unexpectedly dark, bright or patchy, compare without lightmaps and send those diagnostics. The game may use directional lightmaps, shadow masks, mixed lighting, light probes, custom shader inputs or additional color grading; those are not reproduced here. RGBM decoding uses runtime decode constants when available and desktop Unity defaults otherwise; HDR lightmaps are read directly and compressed into a preview range of 0–8. The static-batch atlas-space assumption and actual illumination strength need in-game verification. Atlas mip filtering can reveal seams. The original lighting bundles remain unmodified.

There are tests for UV preservation, atlas transforms, static batches, missing textures, broken sidecars and conflicting lightmap IDs. The actual rendering and Unity capture still need to be tested in-game.
