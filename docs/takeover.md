# Experimental render takeover (0.0.5)

Eventually I would like Al Dente to be the only window you see. For now takeover only works in races and is experimental. See [interface.md](interface.md) for the input and HUD stuff. By default both windows are visible. Launch with `./launch.sh` or `tools/session.py` and wait until you have a live race.

- F5 in Al Dente stops Unity from drawing the world but keeps its window open. You can still use the original window for keyboard/controller input.
- F4 requests suppression plus hiding the original Unity window. Use windowed
  game mode for this experiment. F6 and a fresh keyed HUD are required. Test forwarded keyboard input and
  keyed HUD first in F5 mode.
- Press the same key again to release. F3 (free camera), closing Al Dente,
  a stalled live stream, and scene switches also release takeover. Repeat the
  opt-in after a new race is ready. For now the menus stay visible.
- If the game cannot recover its window, close the viewer, wait a few seconds,
  then restart the game via Steam if necessary. No permanent game files or
  camera settings are modified. A hung Unity process may still need restarting.

Rather than permanently hiding the game, the viewer writes a two-line lease for the current capture in the active session folder. It renews at most four times a second after successful live draws. The
bridge rejects stale leases (>2.5 seconds) and non-race scenes. It leaves the
camera components enabled so the live camera still has a source, but limits onscreen perspective camera culling during the render callbacks,
retaining the standard UI layer. Original settings are restored after each
render pass (see [takeover fix](takeover-fix.md)). Orthographic and render-texture
cameras are untouched; post-processing and presentation may still execute.

The Win32 window helper is isolated in the bridge (Wine supplies those APIs).
A timer attempts to show the original window if lease renewal or Unity's main
thread stops. Restoring the actual Unity camera settings still needs to happen on Unity's main thread.
`Application.runInBackground` is enabled while the session is active and
restored afterwards. Game-specific focus pauses, animation culling, and
background input have not been verified. Linux viewer lease file replacement
is isolated in `native/takeover.hpp` for a future Windows port.

The newer interface mode forwards input and draws the captured HUD. We still need to get rid of Unity's remaining post-processing and eventually draw the UI ourselves. This isn't a full replacement yet.
