# Architecture

The idea isn't to remake Garfield Kart. Unity still runs the actual game and Al Dente handles the rendering. There is no gameplay logic in the native viewer.

```text
Game (Unity / Proton)
  BepInEx bridge
    -> scene exports and texture/lightmap readback
    -> localhost UDP camera, object and animation snapshots
    -> experimental UI frame files
    <- experimental input snapshots and takeover leases
Host (Linux)
  Python launcher -> session supervisor -> scene recovery / asset database
  Native C++ viewer -> Vulkan world rendering and UI composition
```

## Source tree

| Location | Responsibility |
| --- | --- |
| `bridge/` | C# scene export, live state, session capture, input and takeover |
| `native/` | Capture parsing, live protocols, culling, Vulkan rendering |
| `native/shaders/` | GLSL material, lighting and UI shaders |
| `tools/` | Unity asset recovery, local database, session manager, Tk launcher |
| `tests/` | Synthetic protocol, geometry, material, cache and session tests |
| `docs/` | Implementation and testing notes |

The bridge and viewer talk through local files and UDP, rather than sharing a process. Assets are extracted locally from the installed game. There is no need to send the entire scene every frame: capture/recovery and live updates are separate.

## Implementation notes

- [Capture format](format.md) and [terrain](../TERRAIN.md)
- [Lighting](lighting.md), [water](water.md), [performance](performance.md)
- [Live protocols](live.md), [skeletal animation](animation.md)
- [Persistent sessions](session.md), [interface](interface.md)
- [Renderer takeover](takeover.md) and [current fixes](takeover-fix.md)

Some of these docs were written for earlier versions. For current usage, go by the session, interface and takeover-fix docs.

## What I want to focus on

1. Reliable camera tracking, input forwarding and UI presentation.
2. Automatic scene transitions, lower loading latency and bounded export storage.
3. Native UI, dynamic item spawning, particles and visual parity.
4. Independent single-window gameplay with Unity world rendering suppressed.
5. Enhanced graphics after a stable classic rendering baseline.

Linux is the priority for now. Keep the platform-specific file, socket and window code separate so a Windows port is less of a problem later.
