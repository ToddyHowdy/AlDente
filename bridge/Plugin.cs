using System;
using System.IO;
using System.Collections;
using BepInEx;
using BepInEx.Configuration;
using UnityEngine;
using UnityEngine.SceneManagement;

namespace AlDente
{
    [DefaultExecutionOrder(10000)]
    [BepInPlugin("aldente.render.bridge", "Al Dente Bridge", "0.0.5")]
    public sealed class Plugin : BaseUnityPlugin
    {
        private ConfigEntry<KeyboardShortcut> exportKey;
        private ConfigEntry<bool> includeBatched;
        private ConfigEntry<string> outputFolder;
        private ConfigEntry<bool> liveEnabled;
        private ConfigEntry<int> livePort, liveRate, skinRate;
        private LiveLink live;
        private SessionCapture session;
        private RenderTakeover takeover;
        private ConfigEntry<float> settleSeconds;
        private ConfigEntry<float> uiRate;
        private UiCapture ui;
        private InputPump inputPump;

        private void Awake()
        {
            exportKey = Config.Bind("Export", "Hotkey", new KeyboardShortcut(KeyCode.F8), "Capture the current scene.");
            includeBatched = Config.Bind("Export", "IncludeStaticBatches", false,
                "Experimental: static batched meshes may be combined or transformed incorrectly.");
            outputFolder = Config.Bind("Export", "OutputFolder", "AlDenteExports", "Absolute path or path relative to the game directory.");
            liveEnabled = Config.Bind("Live", "Enabled", true, "Stream camera and dynamic renderer poses to localhost after a successful F8 capture.");
            livePort = Config.Bind("Live", "Port", 42173, "Local UDP port; match --live-port in the viewer.");
            liveRate = Config.Bind("Live", "Rate", 120, "Maximum packets per second, bounded by the game's frame rate.");
            skinRate = Config.Bind("Live", "SkinRate", 12, "Baked skeletal pose updates per second (0 disables, maximum 30).");
            settleSeconds = Config.Bind("Session", "SettleSeconds", 3f, "Wait for the scene/player to stabilize before automatic capture.");
            session = new SessionCapture(Logger);
            takeover = new RenderTakeover(Logger);
            uiRate = Config.Bind("Interface", "UiRate", 15f, "UI capture frames per second (1–30; 0 disables).");
            var bindings = Config.Bind("Interface", "InputBindings", "Horizontal+=right,d;Horizontal-=left,a;Vertical+=up,w;Vertical-=down,s;Submit=return,space;Cancel=escape;Jump=space;Fire1=left ctrl,mouse0;Fire2=left alt,mouse1;Fire3=left shift;Accelerate=up,w;Brake=down,s;Drift=space;Item=left ctrl", "Named legacy Input axes/buttons. Direct KeyCode queries use the actual viewer keys.");
            var enableInput = Config.Bind("Interface", "EnableInputHooks", true, "Install experimental managed legacy input hooks at startup.");
            if (enableInput.Value)
            {
                try { ForwardedInput.Install(bindings.Value, Logger); }
                catch (Exception e) { Logger.LogWarning("Input setup: " + e.Message); }
            }
            inputPump = gameObject.AddComponent<InputPump>();
            inputPump.PathProvider = () => session.InputPath;
            ui = new UiCapture(Logger);
            StartCoroutine(CaptureUi());
            Logger.LogInfo("Al Dente 0.0.5 ready. Start the session launcher or press " + exportKey.Value + ".");
        }

        private void LateUpdate()
        {
            // Run after most gameplay/camera updates, independent of viewer FPS.
            bool manual = exportKey.Value.IsDown();
            string folder = Path.Combine(Paths.GameRootPath, outputFolder.Value);
            bool automatic = false;
            if (liveEnabled.Value)
            {
                try { automatic = session.Poll(folder, Mathf.Clamp(settleSeconds.Value, 0.5f, 30f), manual); }
                catch (Exception e) { Logger.LogWarning("Session detection: " + e.Message); }
            }
            try
            {
                takeover.Tick(liveEnabled.Value && session.Active, session.TakeoverLease,
                    session.ReadyCapture, manual || automatic, ForwardedInput.Enabled);
            }
            catch (Exception e)
            {
                takeover.Restore();
                Logger.LogWarning("Takeover: " + e.Message);
            }
            if (!manual && !automatic)
            {
                if (live != null) { if (liveEnabled.Value) live.Tick(); else live.Stop(); }
                return;
            }
            try
            {
                Directory.CreateDirectory(folder);
                string name = SceneManager.GetActiveScene().name;
                foreach (char invalid in Path.GetInvalidFileNameChars()) name = name.Replace(invalid, '_');
                string path = Path.Combine(folder, name + "-" + DateTime.Now.ToString("yyyyMMdd-HHmmss-fff") + ".ald");
                if (live != null) { live.Dispose(); live = null; }
                if (liveEnabled.Value)
                {
                    live = new LiveLink(livePort.Value, liveRate.Value, Logger, skinRate.Value);
                    live.BeginCapture();
                }
                SceneExporter.Capture(path, includeBatched.Value, Logger, live);
                if (live != null) { live.FinishCapture(path); session.Ready(path); }
            }
            catch (Exception exception)
            {
                if (live != null) { live.Dispose(); live = null; }
                Logger.LogError("Capture failed: " + exception);
                session.Failed(exception.Message);
            }
        }
        private IEnumerator CaptureUi()
        {
            var end = new WaitForEndOfFrame();
            while (true)
            {
                yield return end;
                if (ui != null) ui.Capture(session.UiPath, takeover.Keyed, uiRate.Value);
            }
        }
        private void OnDestroy()
        {
            if (ui != null) ui.Dispose();
            if (inputPump != null) Destroy(inputPump);
            if (takeover != null) takeover.Dispose();
            try { ForwardedInput.Stop(); } catch (Exception e) { Logger.LogWarning("Input shutdown: " + e.Message); }
            if (session != null) session.Closed();
            if (live != null) live.Dispose();
        }
    }
}
