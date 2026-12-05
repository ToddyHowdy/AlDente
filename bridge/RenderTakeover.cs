using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using BepInEx.Logging;
using UnityEngine;

namespace AlDente
{
    // All Unity operations stay on the main thread. The timer may only ask
    // Win32 to restore our own window if the main thread or viewer stops.
    internal sealed class RenderTakeover : IDisposable
    {
        private sealed class CameraState
        {
            public int Mask;
            public CameraClearFlags ClearFlags;
            public Color Background;
        }
        private readonly Dictionary<Camera, CameraState> cameras = new Dictionary<Camera, CameraState>();
        private readonly ManualLogSource log;
        private readonly object windowLock = new object();
        private readonly Timer watchdog;
        private IntPtr hiddenWindow;
        private string watchdogLease;
        private DateTime lastTickUtc;
        private bool watchdogReleased;
        private bool backgroundSaved, oldBackground;
        private string mode = "normal";
        private float nextPoll;
        private bool keyRequested;
        private Camera sampledCamera;
        private Vector3 cameraSample, playerSample;
        private float sampleAt;
        private static readonly Color KeyColor = new Color(1, 0, 1, 1);
        public bool Keyed { get; private set; }

        public RenderTakeover(ManualLogSource log)
        {
            this.log = log;
            watchdog = new Timer(CheckWindow, null, 500, 500);
            Camera.onPreCull += BeforeCull;
            Camera.onPostRender += AfterRender;
        }

        public void Tick(bool sessionActive, string lease, string capture, bool forceRelease, bool keyBackground)
        {
            // Restore any render state left behind by a skipped post-render callback.
            RestoreCameraStates();
            Keyed = false;
            keyRequested = keyBackground;
            // A live session may be controlled from another window. Restore the
            // original setting when the session ends, not just when F4 is used.
            if (sessionActive && !backgroundSaved)
            {
                oldBackground = Application.runInBackground;
                backgroundSaved = true;
                Application.runInBackground = true;
            }
            else if (!sessionActive && backgroundSaved)
            {
                Application.runInBackground = oldBackground;
                backgroundSaved = false;
            }
            if (sessionActive) Application.runInBackground = true;
            lock (windowLock) lastTickUtc = DateTime.UtcNow;
            if (forceRelease || !sessionActive || lease == null || capture == null)
            {
                Restore(); return;
            }
            // Never keep a hidden game without a fresh input stream and at least
            // one successfully installed managed input hook.
            if (mode == "hide" && !ForwardedInput.ReadyForTakeover)
            {
                log.LogWarning("Takeover: input forwarding lost; restoring Unity.");
                Restore(true);
                lock (windowLock) watchdogReleased = true;
                return;
            }
            float now = Time.realtimeSinceStartup;
            if (now < nextPoll) return;
            nextPoll = now + 0.2f;
            string requested = ReadMode(lease, capture);
            // Menus and loading scenes must remain usable in the original game.
            if (requested == "normal" || GameObject.Find("Player(Clone)") == null || LiveLink.FindCamera() == null)
            {
                Restore(); return;
            }
            bool released;
            lock (windowLock) released = watchdogReleased;
            if (released)
            {
                Restore(true); // restore cameras too, but do not immediately hide again
                return;
            }
            if (requested == "hide" && !ForwardedInput.ReadyForTakeover)
            {
                log.LogWarning("Takeover: enable working input forwarding before hiding Unity.");
                Restore(true);
                lock (windowLock) watchdogReleased = true;
                return;
            }
            if (requested != mode)
            {
                Restore();
                if (requested == "hide" && !Hide(lease))
                {
                    log.LogWarning("Takeover: Unity window could not be hidden; leaving original rendering enabled. Release the request before retrying.");
                    lock (windowLock) watchdogReleased = true;
                    return;
                }
                mode = requested;
                log.LogInfo("Takeover: " + mode + " (F4/F5 in Al Dente to release)");
            }
            CheckCameraMotion(now);
        }

        // The game must see its original camera settings during Update and
        // LateUpdate. Suppress geometry only around Unity's actual render pass.
        private void BeforeCull(Camera camera)
        {
            if (mode == "normal" || camera == null || !camera.enabled ||
                camera.orthographic || camera.targetTexture != null) return;
            int uiLayer = LayerMask.NameToLayer("UI");
            int uiMask = uiLayer < 0 ? 0 : 1 << uiLayer;
            if ((camera.cullingMask & ~uiMask) == 0) return;
            AfterRender(camera);
            cameras.Add(camera, new CameraState { Mask = camera.cullingMask,
                ClearFlags = camera.clearFlags, Background = camera.backgroundColor });
            camera.cullingMask &= uiMask;
            // Do not clear the colour buffer for a depth-only overlay camera.
            if (camera.clearFlags == CameraClearFlags.Skybox || camera.clearFlags == CameraClearFlags.SolidColor)
            {
                camera.clearFlags = CameraClearFlags.SolidColor;
                if (keyRequested) { camera.backgroundColor = KeyColor; Keyed = true; }
            }
        }

        private void AfterRender(Camera camera)
        {
            CameraState state;
            if (camera == null || !cameras.TryGetValue(camera, out state)) return;
            RestoreCamera(camera, state);
            cameras.Remove(camera);
        }

        private static void RestoreCamera(Camera camera, CameraState state)
        {
            if (camera == null) return;
            camera.cullingMask = state.Mask;
            camera.clearFlags = state.ClearFlags;
            camera.backgroundColor = state.Background;
        }

        private void RestoreCameraStates()
        {
            foreach (var item in cameras) RestoreCamera(item.Key, item.Value);
            cameras.Clear();
        }

        // Diagnostic fail-open: a kart travelling far while the chase camera
        // stays fixed can indicate a visibility-dependent game camera script.
        // A fixed-camera cutscene can also trigger this; release rather than
        // attempt to override the game's camera logic.
        private void CheckCameraMotion(float now)
        {
            Camera camera = LiveLink.FindCamera();
            GameObject player = GameObject.Find("Player(Clone)");
            if (camera == null || player == null) { sampledCamera = null; return; }
            if (sampledCamera != camera)
            {
                sampledCamera = camera;
                cameraSample = camera.transform.position;
                playerSample = player.transform.position;
                sampleAt = now;
                return;
            }
            if (now - sampleAt < 1.5f) return;
            float cameraDistance = Vector3.Distance(camera.transform.position, cameraSample);
            float playerDistance = Vector3.Distance(player.transform.position, playerSample);
            cameraSample = camera.transform.position;
            playerSample = player.transform.position;
            sampleAt = now;
            if (playerDistance > 10f && cameraDistance < 0.1f)
            {
                log.LogWarning("Takeover: camera stopped following while player moved " + playerDistance +
                    "; restoring original rendering. Camera: " + camera.name);
                Restore(true);
                lock (windowLock) watchdogReleased = true;
            }
        }

        private static bool Fresh(string path)
        {
            try
            {
                return path != null && File.Exists(path) &&
                    Math.Abs((DateTime.UtcNow - File.GetLastWriteTimeUtc(path)).TotalSeconds) < 2.5;
            }
            catch (Exception) { return false; }
        }
        private static string ReadMode(string path, string capture)
        {
            if (!Fresh(path)) return "normal";
            try
            {
                string[] lines = File.ReadAllLines(path);
                if (lines.Length == 2 && lines[0] == capture && (lines[1] == "hide" || lines[1] == "suppress")) return lines[1];
            }
            catch (Exception) { }
            return "normal";
        }

        private bool Hide(string lease)
        {
            lock (windowLock)
            {
                try
                {
                    IntPtr window = GameWindow.Find();
                    if (window == IntPtr.Zero) return false;
                    hiddenWindow = window;
                    watchdogLease = lease;
                    GameWindow.ShowWindow(window, 0); // SW_HIDE
                    if (GameWindow.IsWindowVisible(window)) { ShowLocked(); return false; }
                    return true;
                }
                catch (Exception e)
                {
                    ShowLocked(); log.LogWarning("Takeover window: " + e.Message); return false;
                }
            }
        }
        private void CheckWindow(object unused)
        {
            lock (windowLock)
            {
                if (hiddenWindow != IntPtr.Zero && (!Fresh(watchdogLease) ||
                    (DateTime.UtcNow - lastTickUtc).TotalSeconds > 3))
                {
                    ShowLocked();
                    watchdogReleased = true;
                }
            }
        }
        private void ShowLocked()
        {
            if (hiddenWindow != IntPtr.Zero)
            {
                try
                {
                    if (GameWindow.IsWindow(hiddenWindow)) GameWindow.ShowWindowAsync(hiddenWindow, 8); // SW_SHOWNA
                }
                catch (Exception) { }
                hiddenWindow = IntPtr.Zero;
            }
            watchdogLease = null;
        }
        public void Restore(bool keepWatchdog = false)
        {
            RestoreCameraStates();
            Keyed = false;
            sampledCamera = null;
            lock (windowLock) { ShowLocked(); if (!keepWatchdog) watchdogReleased = false; }
            if (mode != "normal") log.LogInfo("Takeover released; original rendering restored.");
            mode = "normal";
        }
        public void Dispose()
        {
            Camera.onPreCull -= BeforeCull;
            Camera.onPostRender -= AfterRender;
            watchdog.Dispose(); Restore();
            if (backgroundSaved) { Application.runInBackground = oldBackground; backgroundSaved = false; }
        }

        // Isolate Win32 calls here; the same Windows API is provided by Wine.
        private static class GameWindow
        {
            private delegate bool EnumCallback(IntPtr window, IntPtr param);
            [DllImport("user32.dll")] private static extern bool EnumWindows(EnumCallback callback, IntPtr param);
            [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
            [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr window, StringBuilder name, int capacity);
            [DllImport("kernel32.dll")] private static extern uint GetCurrentProcessId();
            [DllImport("user32.dll")] internal static extern bool IsWindowVisible(IntPtr window);
            [DllImport("user32.dll")] internal static extern bool IsWindow(IntPtr window);
            [DllImport("user32.dll")] internal static extern bool ShowWindow(IntPtr window, int command);
            [DllImport("user32.dll")] internal static extern bool ShowWindowAsync(IntPtr window, int command);
            internal static IntPtr Find()
            {
                uint ownPid = GetCurrentProcessId();
                IntPtr result = IntPtr.Zero;
                EnumWindows(delegate(IntPtr window, IntPtr param)
                {
                    uint pid; GetWindowThreadProcessId(window, out pid);
                    if (pid != ownPid || !IsWindowVisible(window)) return true;
                    var name = new StringBuilder(128);
                    GetClassName(window, name, name.Capacity);
                    if (name.ToString() != "UnityWndClass") return true;
                    result = window; return false;
                }, IntPtr.Zero);
                return result;
            }
        }
    }
}
