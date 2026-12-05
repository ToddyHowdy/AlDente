# Live connection (0.0.4)

These notes are mostly about how live rendering originally worked and how the rigid object packets work. For the newer stuff, see [sessions](session.md), [animation](animation.md) and [input/UI](interface.md).

Unity still runs the actual game, including input and physics. When you press F8, the bridge starts sending live state over localhost UDP. We recover the scene once and then only send the things that need to change. Run the viewer with `--live` and stay in the same race for manual testing. An offline race or time trial is best.

The bridge's `[Live]` config has `Enabled`, `Port` (42173) and `Rate` (default 120, bounded by Unity's frame rate). Restart the game or capture again after configuration changes. `--live-port PORT` must match the bridge. Only one viewer can bind a given port. This UDP path is local only and doesn't accept input or executable data from the viewer. The later input system uses a separate file protocol.

## Wire format

All integers and IEEE-754 floats are little-endian. The camera datagram remains exactly 116 bytes, without padding. The coherence patch sends `ALDLIVE2` on the wire (the disk sidecar is still `ALDLIVE1`); the viewer also accepts legacy V1 datagrams:

| Offset | Type | Field |
|---:|---|---|
| 0 | 8 ASCII bytes | `ALDLIVE2` (or legacy `ALDLIVE1`) |
| 8 | 16 bytes | capture token (raw `Guid.ToByteArray()` order) |
| 24 | u32 | sequence number, wrapping |
| 28 | u32 | flags (bit 0 = player pose available; other bits zero) |
| 32 | 9 floats | camera position, forward, up |
| 68 | 3 floats | vertical FOV in degrees, near, far |
| 80 | 9 floats | player position, forward, up (zero if unavailable) |

Coordinates already have Unity Z reflected. The receiver checks the token, packet size, flags, finite values, camera basis and projection, and accepts only newer sequences (modulo 2^32). It drains up to 512 datagrams per viewer frame, rendering the newest received state without waiting for the game. If nothing arrives for one second, the title says STALE and the last pose stays on screen. It will follow again if the stream comes back. A new capture gets a new token, so in manual mode you need to open that capture in the viewer.

The stats in the title are useful when something isn't working. They show packet rate, time since the last accepted packet arrived (not actual end-to-end latency), estimated gaps, rejected packets and whether the camera is free or following. A source restart or a different scene requires a fresh capture. F3 releases the live camera into a free camera initialized at the latest received position/direction; it does not stop packet reception.

## Capture metadata

`<capture>.ald.live` is a UTF-8 text file: magic, 32-character token hex, player availability (0/1), and, if available, nine player pose floats, range count, then pairs of index start/count. Offline recovery copies it to the recovered capture because recovery only appends indices. It removes stale live metadata when no source metadata exists. The original geometry and material formats are unchanged. Static viewer mode does not read the new sidecar.

If you use the old 0.0.3 rigid player fallback, it looks for `Player(Clone)` hierarchy. Only successfully exported mesh ranges belonging to that root are tagged. At render time their world-space positions and normals are transformed by `currentPose * inverse(capturedPose)`, using a GPU object buffer and per-draw instance index. Moved ranges use transformed bounds. Materials and textures remain unchanged. Everything attached to that root moves as a single piece, including the static shadow and pose. Don't expect steering wheels, suspension, skinning, other racers, moving props or effects to work in this fallback. Deferred/unreadable player meshes are not tagged. Use `--no-live-kart` if the chosen root or range coverage is wrong.

The camera assumes a perspective camera without a custom projection matrix. It uses the viewer's aspect ratio; match the game's aspect for closer framing. The original live mode did not forward input, draw the HUD or turn off Unity rendering. Unless you are using the newer interface mode, keep the game focused for controls. If it pauses in the background, the stream may pause as well. Scene transitions detected by active scene handle or destroyed player expire the session; captures should be recreated on race changes.

## Dynamic renderers (0.0.4)

Rather than moving the whole kart as one object, 0.0.4 registers each successfully captured non-batched renderer separately (including baked skinned meshes and non-batched meshes that need recovery). There can be up to 4096 slots per session. Static batches are never moved as a single object's transform. Slots are not Unity instance IDs; the instance IDs only link deferred meshes to their recovered index intervals.

The `<capture>.ald.objects` text sidecar contains `ALDOBJ01`, the same token as `.live`, the number of slots, and five integers per row: slot, signed Unity renderer ID, first index, index count, player flag. A zero first/count denotes a missing deferred range; recovery fills it if the mesh is recovered and leaves it empty otherwise. Native ranges stay unchanged. No range may overlap. The recovered sidecar is written atomically; static and older live captures remain readable.

Each additional UDP packet contains a 32-byte header (`ALDOBJ02`, 16-byte capture token, u32 camera-frame sequence, u32 record count), followed by up to 16 records of 72 bytes: u32 slot, u32 visible flag, and 16 column-major floats (affine matrix). Maximum payload is 1184 bytes. The bridge sends a complete object snapshot each game update, even for stationary slots. The viewer stages the camera and all registered slots with the same sequence, and publishes them together only when complete. An incomplete frame is discarded when a newer sequence arrives; the last complete frame stays on screen. This uses more bandwidth, but it means the kart body, wheels and camera won't be rendered from different rigid snapshots. We also recover automatically from dropped packets. Camera-only and rigid-player fallback modes accept camera packets without waiting for object slots. The viewer still accepts older `ALDOBJ01` delta packets independently for compatibility with the earlier bridge. In manual mode a new capture still needs a viewer restart.

The matrix is the reflected world-space delta `S * currentWorld * inverse(captureWorld) * S` with `S = diag(1,1,-1,1)`. It moves original world-space vertices directly, including independently parented wheels. Baked skinned meshes use their skeleton root bone as the rigid anchor when available; the pose itself is not re-skinned. The player capture selects the highest active LOD per enabled LOD group and excludes shadow-only renderers (listed in `.excluded-renderers.tsv`). LOD switching is not synchronized. The GPU reads a matrix array in a storage buffer indexed by the draw's first instance. The CPU transforms the original draw AABB and sorts water with its current bounds. Static geometry skips matrix work. Moved objects use scene lighting instead of dragging a baked lightmap through the world. The game is never blocked waiting for the viewer. Hidden/destroyed registered renderers are skipped until visible again. No network input is accepted by the game.

The object stats in the title show how many slots have received packets, updates per second and malformed packets. That number doesn't tell you how many objects are actually moving or visible. `--no-live-objects` disables the new path and falls back to rigid player movement; combining it with `--no-live-kart` leaves the camera only. Without `--live`, the snapshot is unchanged.

The rigid-only path still uses the original baked character pose. The later skin stream below handles deformation. Changing mesh/material contents, objects that weren't captured or spawn later, particles and interpolation still need work. For manual testing, capture after the opponents have spawned and stay in that race. Whether all wheels and opponents show up depends on the active renderer hierarchy and whether recovery finds their meshes.

## Skeletal deformation extension

See [animation.md](animation.md) for the independent, optional `ALDSKIN1` pose stream. The camera/object V2 snapshot protocol is unchanged.

## Persistent sessions (0.0.5)

Manual live capture still requires a new viewer launch for a new token. The optional [session launcher](session.md) automates capture/recovery and replaces the scene and receivers in the same window when the token changes.
