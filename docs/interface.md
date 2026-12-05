# Experimental input and UI (0.0.5)

The main goal here is to get to a point where you can actually play Garfield Kart through Al Dente. For now Unity still draws the original HUD and menus. Al Dente takes that frame and puts it over its own world rendering. The main menu is just mirrored; we haven't recreated the interface in Vulkan yet. Keep the game windowed when testing.

## How to test it

1. Start a session with `./launch.sh`. Focus Al Dente and press **F6** to enable
   input forwarding and UI preview. Try navigating the main menu first. The
   original window remains visible in menus and during transitions.
2. Enter a race and wait for live synchronization. Press **F5** to suppress
   Unity's world and enable the chroma-keyed HUD. Verify keyboard input, camera
   motion, menus and HUD while both windows are visible.
3. If this works, press **F4** to request hiding the original window. A fresh
   keyed frame is required for this step in interface mode. If frames stop,
   the viewer releases takeover. F4 again restores the original window.
4. F6 disables forwarding. Escape is passed to the game when F6 is on;
   **F10** always exits Al Dente. F3 toggles the free camera and releases
   takeover. Scene changes release takeover; re-enable F5/F4 per race.

If something breaks when hiding the window, press F4 or F10 and let the lease expire. If Unity itself is stuck you may need to restart it through Steam. None of the actual game files are changed.

## How it works

`native/input_forward.hpp` publishes a focused keyboard/mouse snapshot at up
to 120 Hz in the active session directory. The bridge clears keys when focus
is lost or the snapshot is older than 0.6 seconds. There is no need to hook the system keyboard or send global key events. `ForwardedInput.cs` uses HarmonyX
(already supplied by BepInEx 5) to replace legacy `UnityEngine.Input` call
sites in managed game and UI assemblies. A separate early-update behaviour
reads the snapshot. Named axis/button mappings are configurable; unmapped
calls fall back to original input and produce a diagnostic message. Direct
key queries use the translated physical GLFW keys. A very quick tap might not make it into a snapshot. Gamepads, mouse wheel, text entry, custom input plugins and the game's focus/pausing behaviour still need work or testing.

`UiCapture.cs` captures the game at end of frame, scales it to 960x540, and
writes a fixed-size RGBA8 file. At the default 15 Hz this transfers about
31 MB/s through the session directory (including disk-backed file writes).
Reading that much data back from the GPU may also hurt performance. `UiRate` in the BepInEx `[Interface]`
section can be lowered; 0 disables captures. The Vulkan viewer reuses one
image and one staging buffer, uploading only newly received frames. The
fullscreen UI pass disables depth testing and discards magenta pixels in
keyed mode. This is a chroma key, not proper alpha compositing. Some semi-transparent UI, post effects, magenta graphics and camera-space canvases might look wrong or just not show up. The original window still stays open in the menus, so we aren't quite at single-window play yet.

## Wire formats

Files live under `AlDenteExports/.session/<session-token>/`.

- `input.txt`: four UTF-8/ASCII lines: `ADI1`, focus (`0`/`1`), normalized
  mouse x/y (bottom-left origin), space-delimited Unity KeyCode integers.
  The viewer atomically replaces the file and removes it when disabled.
- `ui.rgba`: 16-byte header: magic `ADU1`, little-endian uint32 width (960),
  height (540), mode (0 full frame, 1 keyed race, 2 menu). Followed by
  tightly packed bottom-up RGBA8 pixels. The viewer rejects incorrect
  lengths, dimensions, and modes and ignores frames older than one second.

There are tests for the native parser, but that doesn't tell us if input and UI actually work in the game. The full Vulkan/GLSL and C# builds, Harmony hooks and UI readback from a hidden Proton window all need local testing. The file transport and Win32 helper are kept separate with a later Windows port in mind.
