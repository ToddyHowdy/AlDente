# Performance (0.0.2)

A few things that helped get the viewer running faster back in 0.0.2. The notes here are from that update, not a description of every current rendering setting.

- Rather than reading every vertex separately, we read the geometry in bulk on little-endian IEEE-754 hosts. We still check for nonfinite values and invalid indices. Other hosts can use the portable reader.
- Static vertex/index buffers live in device-local memory. We upload using host-visible staging buffers, transfer barriers and batches of up to 64 MiB (larger individual uploads are fine). The temporary allocations are kept until the queue finishes the batch.
- There is no real need to draw things completely outside the camera view. Each draw range has a world-space AABB and is skipped if it is entirely outside the Vulkan clip volume. The sky is excluded from culling. This doesn't add backface culling, delete geometry, change LODs or reorder draws. F2 toggles it. The triangle stats in the title are submitted/total, not how many triangles actually get rasterized.
- Mipmaps are generated with linear image blits where the sRGB format supports them. Unsupported devices retain one level. Anisotropy is capped at 4x and enabled only when the device supports it. Mipmaps increase texture storage by up to roughly one third; alpha coverage at a distance is not preserved exactly. Generation also costs some startup time.
- Once the GPU has the geometry and textures, we can free the CPU copies. There was no need to change the capture or material formats for this.

## Comparing performance

If you want to compare FPS, use the same recovered capture, resolution and camera position (C). Give the window a moment to settle and try it with F2 off and on. Console timings report scene load, GPU setup (including window initialization) and first frame submitted; these exclude offline recovery. Append `--no-mips` to the viewer command to compare against base-level filtering without anisotropy. At this point FIFO/VSync and one frame in flight were unchanged (later builds disable VSync by default). How much of a difference this makes depends on the GPU, scene, camera and driver.

References: [Khronos mipmap generation](https://docs.vulkan.org/samples/latest/samples/api/texture_mipmap_generation/README.html).
