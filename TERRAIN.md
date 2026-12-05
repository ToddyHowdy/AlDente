# Terrain (0.0.2)

These are the notes from when I first got the layered terrain working. Back then this needed a rebuild of both the viewer and bridge, followed by a fresh F8 capture. The changes are already in the current source.

## How the terrain works

`GKHD/VertexColorBlendTriplanar` and its `_Low` variant use three textures: `_T_Diffuse_VR` (red/rock), `_T_DiffuseVG` (green/grass) and `_T_DiffuseVB` (blue/soil). Each texture is projected along the three world axes. The surface normals and normalized RGB vertex colours determine how the textures blend together.

There was no real need to change the 44-byte vertex format. Terrain uses the RGB field for the original vertex colours, while everything else keeps the preview colour. For recovered meshes the colours come from UnityPy's `MeshHandler.m_Colors`.

`ALDMAT2` adds the green and blue texture IDs and their UV transforms (scale X/Y, offset X/Y) to each `ALDMAT1` draw row. Mode -3 is terrain and -4 is unlit sky (in the cutoff field). `ALDMAT1` still works and the textures share the existing deduplicated cache.

The sky uses `_BaselayerRGB` with its original UVs and unlit colour. Boost uses `_MainTexure` as its albedo property and leaves use alpha cutoff.

## What isn't quite right

This isn't the actual shader from the game. The blend equations, projection sharpness and texture scale still need to be compared against Unity. When the material ST scale is (1,1), the triplanar preview uses 0.1 repeats per world unit. You can change that in `TerrainLayer` in `MaterialCapture.cs`. If vertex colours are missing, recovered meshes use grass and print a warning.

At this point in 0.0.2 there were no normal maps, lightmaps, height blending, water, mipmaps or accurate transparent effects. Some of those have since been added. Foliage may also be using the wrong alpha channel.

## Testing the terrain

The native scene/texture loader compiled and passed CTest. The recovery and material tests and `tests/test_terrain.py` passed too. Those tests don't verify the actual shaders or Unity export. The full Vulkan/GLSL and BepInEx builds and gameplay need local testing.

On Catz in the Hood there should be a nonzero `Terrain triangles` count in the recovery/viewer output. At this stage the draw file started with `ALDMAT2` (later versions use `ALDMAT3`). The audit has `shader_triangles` and checks the texture files for each layer.

## The other terrain shader (0.0.2)

E3C1 uses `GKHD/VertexColorBlendTexure`, which was found in the material audit. It has `_T_Diffuse_VG` rather than `_T_DiffuseVG`. The bridge now supports both names (and the equivalent red/blue names).

Mode -5 uses the original mesh UVs instead of triplanar projection, with separate texture transforms and normalized RGB weights. Its default ST scale stays at 1. Mode -3 works as before. The exact shader equations and tiling still need work. `ALDMAT2` didn't need another format change to support this.

A fresh capture is needed to get the layer IDs and blend weights. The recovery log and viewer show `Terrain triangles: ... (UV: ...)`, and the audit reports `shader_triangles.terrain_uv`. Water, waterfalls, normal maps and baked lighting weren't part of this particular update.
