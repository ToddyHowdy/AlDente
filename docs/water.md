# Water rendering (0.0.2)

The water shader is something I want to improve quite a bit later. For now it is an approximation based on the material properties in Garfield Kart, not the original shader.

## Material mapping

| Unity shader | Property | Al Dente role |
| --- | --- | --- |
| `GKHD/SH_Water` | `_T_Foam` | Foam color and mask (sRGB) |
| | `_T_Noise` | Flow variation (linear RGBA) |
| | `_T_WaterNormal` | Packed ripple normal (linear RGBA) |
| `GKHD/FX/SH_WaterFall` | `_Texture0` | Scrolling flow pattern (linear RGBA) |

The capture bridge keeps color and data texture IDs separate and reads data
textures through a linear render target. The Vulkan loader uploads them as
UNORM, leaving the ordinary albedo images in sRGB format. Normal decoding assumes the usual Unity RG/AG packing. This still needs to be checked against the actual textures.

Water uses world-space XZ projection, independently transformed layer UVs,
two scrolling normal samples, noise-modulated foam and a simple directional
highlight. The waterfall uses its original mesh UVs and two scrolling samples.
Animation runs in the viewer using elapsed seconds, even with a static capture.
The scale, movement, colour and opacity aren't quite the same as the original yet.

We draw the opaque stuff first, then the water in a separate pipeline with alpha blending and depth testing but no depth writes. Visible water ranges are sorted back-to-front
by their bounds centers; intersecting or very large transparent surfaces may
still show sorting artifacts. There is no need to create this pass if the scene has no water.
Frustum culling, VSync settings, mipmaps, and the 128-byte draw constants are
retained. Normal/noise textures are not subjected to sRGB decoding.

## Testing

Rebuild both the native viewer and bridge; make a fresh F8 capture on E3C1,
recover it and inspect the output for nonzero `Water triangles` and
`waterfall triangles`. This lets us tell whether the water shaders are actually assigned or we just have an untextured fallback. If a texture cannot be exported or loaded, the material
falls back to a colored opaque preview and reports a warning.

Check whether the water and waterfalls are moving and whether things like bridges actually cover the water as they should. Check FPS and try F2 if needed. Older captures still load but don't have the new texture inputs.

Things still missing from this version: reflections, refraction, depth-aware foam around shorelines, accurate material parameters, underwater rendering and original lighting.
