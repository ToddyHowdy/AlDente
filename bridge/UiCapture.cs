using System;
using System.IO;
using BepInEx.Logging;
using UnityEngine;

namespace AlDente
{
    // Prototype: the original UI is still evaluated and rendered by Unity.
    // Capture the final screen, downsample it, and key out a magenta world
    // clear colour in Al Dente. Menus are presented as opaque screen frames.
    internal sealed class UiCapture : IDisposable
    {
        private const int Width = 960, Height = 540;
        private readonly ManualLogSource log;
        private Texture2D pixels;
        private float next, nextWarning;
        private bool loggedFrame, loggedKeyed;
        public UiCapture(ManualLogSource log) { this.log = log; }
        public void Capture(string path, bool keyed, float rate)
        {
            if (path == null || !ForwardedInput.Enabled || rate <= 0) return;
            float now = Time.realtimeSinceStartup;
            if (now < next) return;
            next = now + 1f / Mathf.Clamp(rate, 1, 30);
            Texture2D screen = null;
            RenderTexture target = null;
            var previous = RenderTexture.active;
            try
            {
                screen = ScreenCapture.CaptureScreenshotAsTexture();
                if (screen == null) return;
                target = RenderTexture.GetTemporary(Width, Height, 0, RenderTextureFormat.ARGB32, RenderTextureReadWrite.sRGB);
                Graphics.Blit(screen, target);
                RenderTexture.active = target;
                if (pixels == null) pixels = new Texture2D(Width, Height, TextureFormat.RGBA32, false);
                pixels.ReadPixels(new Rect(0, 0, Width, Height), 0, 0, false);
                byte[] rgba = pixels.GetRawTextureData();
                if (rgba.Length != Width * Height * 4) return;
                if (!loggedFrame) { log.LogInfo("Al Dente UI: first 960x540 frame captured."); loggedFrame = true; }
                if (keyed && !loggedKeyed) { log.LogInfo("Al Dente UI: keyed HUD capture requested."); loggedKeyed = true; }
                string temp = path + ".tmp";
                using (var stream = new FileStream(temp, FileMode.Create, FileAccess.Write, FileShare.None))
                using (var writer = new BinaryWriter(stream))
                {
                    writer.Write(new byte[] { 65, 68, 85, 49 });
                    writer.Write(Width); writer.Write(Height); writer.Write(keyed ? 1 : GameObject.Find("Player(Clone)") == null ? 2 : 0);
                    writer.Write(rgba);
                }
                if (File.Exists(path))
                {
                    try { File.Replace(temp, path, null); }
                    catch (PlatformNotSupportedException) { File.Delete(path); File.Move(temp, path); }
                    catch (IOException) { File.Delete(path); File.Move(temp, path); }
                }
                else File.Move(temp, path);
            }
            catch (Exception e)
            {
                if (now >= nextWarning) { log.LogWarning("UI capture: " + e.Message); nextWarning = now + 5; }
            }
            finally
            {
                RenderTexture.active = previous;
                if (target != null) RenderTexture.ReleaseTemporary(target);
                if (screen != null) UnityEngine.Object.Destroy(screen);
            }
        }
        public void Dispose() { if (pixels != null) UnityEngine.Object.Destroy(pixels); pixels = null; }
    }
}
