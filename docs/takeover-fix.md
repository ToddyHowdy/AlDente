# Takeover compatibility fix (0.0.5)

F5 could cause the camera to stop following the player and F4 could leave you without any input. These are the fixes included in 0.0.5. Rebuild both the viewer and the bridge after updating. No need to prepare the assets again.

## What changed

- Instead of changing the camera masks permanently, save and restore the settings around `Camera.onPreCull` / `Camera.onPostRender`. Keep the standard UI layer and leave depth-only clears as they are.
- If camera settings haven't been restored, do it in the next LateUpdate.
- Keep Unity's run-in-background setting enabled while the session is active, restoring the original value when it ends.
- Don't hide the game window unless we have a fresh input snapshot and at least one managed input hook installed. The viewer also checks that interface mode is on and there is a recent keyed HUD frame.
- If a player moves more than 10 Unity units over a sampling interval of at least 1.5 seconds while the camera moves less than 0.1 units, restore Unity and latch the fail-safe until the takeover request is released. Fixed-camera cutscenes may also trigger this conservative guard.

## How I would test it

1. Start the session, enter a race, confirm live camera tracking with both windows visible.
2. Press F5 in the Al Dente window. Focus the original game and drive. Verify the Al Dente camera keeps following. Release F5 before the next test.
3. Focus Al Dente, enable F6, test steering and acceleration with both windows visible.
4. Enable F5 and wait for `UI active` in the viewer title. Only then try F4.
5. Press F4 again or F10 to release. On any failure, return to normal mode or close Al Dente; the watchdog should restore the original window.

If the camera still gets stuck, check if `LIVE` changes to `STALE` and whether the other karts and objects are still moving. These BepInEx log lines should help figure out what broke:

```bash
grep -Ei 'Takeover|Al Dente input|Al Dente UI|Live UDP|Live capture' "$GAME/BepInEx/LogOutput.log" | tail -80
```

This still needs to be tested in-game. The game might rely on renderer visibility or focus callbacks, and Proton might stop producing UI frames when the window is hidden. At the time of this fix all nine headless CTest suites and 35 Python tests passed, but those tests only cover native hide authorization and the existing lease/protocol logic, not the camera itself. The full Vulkan and bridge builds were not tested as part of this fix.
