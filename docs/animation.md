# Live skeletal deformation (0.0.4)

For now there is no real need to recreate the animation system. Unity already knows how to animate the characters, so the bridge uses `SkinnedMeshRenderer.BakeMesh` to get their current pose and Al Dente renders it with the existing materials. We send vertices rather than calculating bone weights ourselves. Any blend shapes included in the baked mesh come through as well.

## Capture and coordinate space

The exporter duplicates/remaps vertices per submesh, so we need to remember which original vertex each exported vertex came from. For successfully exported skinned renderers this mapping is kept in emitted order. The `.skins` sidecar looks like this:

```
ALDSKIN1
<32 lowercase hex capture token>
<mesh count>
<1-based object slot> <first exported vertex> <vertex count>
...
```

Recovery only appends vertices, which means we can copy this file as is. The viewer checks the ranges against the object manifest and index buffer. No need to resend or change UVs, colours or indices.

For capture anchor A0, current anchor A and renderer matrix R, the bridge sends S * A0 * inverse(A) * R * bakedPosition, where S reflects Z to match the existing native coordinate system. Normals use the inverse transpose. The existing rigid object delta S * A * inverse(A0) * S then places the pose in the current world. This avoids applying kart translation twice, and keeps stale deformation attached to the latest coherent rigid pose. The skin pose itself can lag by one or more updates.

## Transport

Animation has its own localhost UDP port (camera port + 1, or 1 if the camera port is 65535). The wire format is little-endian:

| Offset | Field |
|---|---|
| 0 | 8 ASCII bytes `ALDSKIN1` |
| 8 | 16-byte capture token |
| 24 | uint32 camera-frame sequence |
| 28 | uint32 object slot |
| 32 | uint32 total emitted vertices for the mesh |
| 36 | uint32 start vertex relative to the mesh (multiple of 48) |
| 40 | uint32 count, 1–48 |
| 44 | count × six float32 values (position xyz, normal xyz) |

Datagrams are at most 1196 bytes. A mesh only gets a new pose once all of its chunks arrive. Duplicate, stale, wrong-session and malformed chunks are rejected. If a chunk is missing, we keep the last complete pose instead of holding up the camera/object stream. Packets are sent without blocking. Capture prioritizes player meshes, with a combined cap of 32768 emitted vertices. Other meshes fall back to rigid root motion. Baking is throttled to 12 Hz per mesh by default, configurable up to 30 Hz; a soft 4096-vertex-per-game-update scheduling budget spreads traffic. Maximum default vertex payload is about 9.4 MB/s before protocol overhead; actual rates may be lower. Baking and transport may impact game-side FPS.

The viewer patches only changed ranges in the GPU-local vertex buffer with `vkCmdUpdateBuffer`, before the render pass, with a transfer-to-vertex-input barrier. Animated draws conservatively bypass frustum culling, since the capture-pose bounds may be stale. Rigid visibility flags remain effective. No changes are made to the original `.ald` format, material assignments or coherent camera protocol.

## Testing

Use a new F8 capture. Check the `skins active/registered ... poses/s err ...` window diagnostics. Compare a character drifting or turning in Unity and Al Dente. `--no-live-skins` disables viewer deformation; to eliminate bridge baking overhead too, set `[Live] SkinRate = 0` and restart the game. Existing static captures and older live captures remain valid. New meshes spawned after F8 and topology changes are not supported. This is quite a bandwidth-heavy way of doing it. Eventually I would like to send bone transforms rather than all these vertices. The native tests check the protocol, not how BakeMesh behaves in the game or how well this performs on an actual Vulkan driver.
