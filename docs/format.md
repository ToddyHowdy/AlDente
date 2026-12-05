# ALDENTE1 capture protocol

The original capture format is fairly simple. Version 1 stores a flattened, static scene in a single file. All integers and IEEE-754 binary32 floats are little-endian and there is no alignment padding.

| Offset | Type | Field |
|---:|---|---|
| 0 | 8 ASCII bytes | `ALDENTE1` (no NUL) |
| 8 | uint32 | Format version = 1 |
| 12 | uint32 | Vertex count (1–8,000,000) |
| 16 | uint32 | Index count (1–24,000,000; divisible by 3) |
| 20 | uint32 | 0 = no camera, 1 = camera captured |
| 24 | 3 floats | Camera world position |
| 36 | 3 floats | Camera forward vector |
| 48 | vertex records | 44 bytes each |
| 48 + 44 × vertex count | uint32 indices | Global triangle list |

A vertex is just 11 floats: position XYZ, normal XYZ, material RGB, UV. Positions and normals use a right-handed coordinate system (Unity Z reflected, Y remains up). Zero normals denote missing normals; UVs default to zero when unavailable. Color is an approximate material tint in [0,1], not a calibrated reconstruction of Unity lighting. Winding is adjusted for reflection and mirrored transforms; the viewer is double-sided. Indices must reference existing vertices. All floats must be finite. Exact file length is `48 + 44 * vertices + 4 * indices`.

Eventually I would like to split the actual mesh data from instances and use stable per-session IDs for transforms. The original V1 file by itself is only a static preview. Live movement and materials are handled separately.

## Geometry recovery sidecar (0.0.1)

The bridge writes `<capture>.ald.meshes.tsv` with one row per encountered enabled mesh renderer. Columns: status, session-local renderer instance ID, Base64 UTF-8 hierarchy path, Base64 mesh name, vertex count, comma-separated `topology:indexCount` pairs (`?:?` for unknown), local mesh bounds (center XYZ, extent XYZ), row-major Unity 4×4 renderer local-to-world matrix, RGB triples per submesh, Base64 shader names. All float strings use invariant culture. Both exported and skipped instances are listed so we can figure out what is missing. `recover` means an unreadable non-batched mesh eligible for offline matching. `sky`, `batch`, `batch-experimental`, `skin-failed`, `failed`, `empty` are diagnostic statuses; `native` and `skinned` indicate geometry already included in the base capture.

A base capture can have zero vertices/indices. In that case the viewer won't be able to render it until recovery adds some triangles. `tools/recover.py` produces a normal ALDENTE1 file without changing the protocol and a JSON report. Recovery reads installed assets only, and does not rewrite the game. Matching a mesh doesn't necessarily mean it is the exact asset or that we have all of its topology. It still needs to look right in-game.

## Static batch recovery

Static batching was a bit of a problem for the original exporter. `batch` rows can now be recovered offline without changing the binary format or manifest. Rows are grouped by name, vertex count and submesh signature. Recovery requires a unique decoded asset, matching bounds for each row and consistent renderer matrices. Each accepted group contributes its entire triangle geometry once, with neutral material tint. The JSON report labels its rows `batch-recovered` and adds `batch_groups` with actual triangle counts. This only tells us that the combined geometry was recovered, not that every submesh belongs to a visible renderer. A later manifest could include the actual static-batch submesh ranges so we can filter them properly.

## Material sidecars (0.0.2)

There was no need to change `ALDENTE1` for materials. The bridge writes `<base.ald>.materials.tsv` with a header and one row per material assignment. Fields are renderer `id`, absolute mesh `submesh`, `first` index offset (`-1` for deferred recovery), `count` (0 for deferred recovery), `texture` (0 means no texture), UV `sx sy ox oy`, RGB `r g b`, `cutoff` (-1 opaque, 0–1 alpha threshold), and Base64 shader and texture-property names (`shader_b64 property_b64`). Runtime IDs are session-local. For static batches, the submesh index is the renderer's `subMeshStartIndex` plus the material slot. Native/skinned ranges are recorded using the actual output indices.

Textures reside in `<base.ald>.textures/<texture id>.rgba`. Each file starts with little-endian uint32 width and height, followed by exactly `width * height * 4` bytes of RGBA8, with the bottom row first (Unity UV origin). RGB is intended as sRGB albedo; alpha is linear. Texture IDs are capture-local, not asset IDs. No mip levels are stored.

Recovery translates those rows to `<output.ald>.draws`: UTF-8 text with `ALDMAT1` on the first line, texture directory on the second (relative to output, or absolute for output elsewhere), then sorted non-overlapping ranges:

```text
first count texture sx sy ox oy r g b cutoff
```

Ranges use global index offsets/counts, divisible by three. They must be within the capture. Gaps use legacy vertex tint and a white 1×1 texture. Recovered geometry retains the exact 0.0.1 index ordering. Missing/conflicting slots use the fallback. Native reader validation includes finite values, texture dimensions (max 8192), byte lengths, index ranges and a 1 GiB total pixel budget. Missing or corrupt textures fall back to white; malformed range metadata is rejected. This is enough to get a material preview on screen. It is not a copy of the original Unity shader.

### Terrain

`ALDMAT2` appends `green blue gsx gsy gox goy bsx bsy box boy` to each draw row. Mode -3 selects triplanar terrain, -4 unlit sky, and -5 UV-mapped terrain. Both terrain modes require all three texture IDs and preserve mesh RGB blend weights in the existing vertex color field. Older ALDMAT1/2 captures remain readable by the updated viewer; older viewers reject unfamiliar negative modes.

### Water modes

ALDMAT2 mode -6 uses the first, green and blue texture slots for foam (sRGB), noise (linear RGBA), and packed normal (linear RGBA), respectively. All three are required; the associated UV transforms are applied to world XZ coordinates. Mode -7 uses the first texture as a linear waterfall pattern, sampled with mesh UVs. Both modes are depth-tested, alpha-blended after opaque geometry, and sorted by draw-range center. The renderer substitutes elapsed seconds into the otherwise unused red tint value at draw time; files do not contain animation state. Original geometry and RGB vertex channels are unchanged.

### Lightmaps and scene lighting

`ALDMAT3` extends every ALDMAT2 draw row with one final integer `lightmap` texture ID (0 means no atlas). Material TSV rows add `lightmap lsx lsy lox loy`, recording the renderer's atlas ID (capture-local texture ID) and original scale/offset. The recovered `.ald.lightuv` starts with ASCII `ALDUV2V1` (8 bytes), uint32 vertex count, then pairs of float32 atlas-space UVs, ordered exactly like ALDENTE1 vertices. `(-1,-1)` means unavailable. Static combined mesh UV1 is assumed atlas-space; nonbatched UV1 receives its renderer's scale/offset.

Lightmap texture files use the existing RGBA8 container with RGB = sqrt(clamp(linear irradiance / 8, 0, 1)) and alpha = 128. They are sampled as UNORM data, not sRGB. This lets us use HDR readback and RGBM decoding without changing the texture container. It isn't lossless HDR.

`.ald.lighting` is a text file: `ALDLIGHT1` followed by five vec4s (20 finite floats): reflected world-space direction with w=1, linear sun RGB with zero w, sky/equator/ground ambient RGB with zero w. The viewer keeps the previous lighting if this file is absent. See [lighting notes](lighting.md).

## Live session metadata (0.0.3)

See [live protocol](live.md) for the optional `.ald.live` sidecar and UDP wire format.
