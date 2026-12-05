using System;
using System.IO;
using System.Text;
using UnityEngine;
using UnityEngine.SceneManagement;
using BepInEx.Logging;

namespace AlDente
{
    // The launcher owns a renewable lease. Without it, automatic captures are
    // disabled, so ordinary gameplay and the manual F8 workflow are unaffected.
    internal sealed class SessionCapture
    {
        private readonly ManualLogSource log;
        private string directory, session, signature, readyCapture;
        private int sequence;
        private float nextPoll, changedAt, retryAt, nextHeartbeat;
        private bool dirty;
        public bool Active { get { return session != null; } }
        public string ReadyCapture { get { return readyCapture; } }
        public string InputPath { get { return Active ? Path.Combine(directory, "input.txt") : null; } }
        public string UiPath { get { return Active ? Path.Combine(directory, "ui.rgba") : null; } }
        public string TakeoverLease { get { return Active ? Path.Combine(directory, "takeover.txt") : null; } }

        public SessionCapture(ManualLogSource log) { this.log = log; }

        public bool Poll(string exports, float settleSeconds, bool force)
        {
            float now = Time.realtimeSinceStartup;
            if (!force && now < nextPoll) return false;
            nextPoll = now + 0.25f;
            string root = Path.Combine(exports, ".session");
            string request = Path.Combine(root, "request.txt");
            string requested = null;
            try
            {
                if (File.Exists(request) && Math.Abs((DateTime.UtcNow - File.GetLastWriteTimeUtc(request)).TotalSeconds) < 15)
                {
                    string text = File.ReadAllText(request).Trim();
                    Guid id;
                    if (Guid.TryParseExact(text, "N", out id)) requested = id.ToString("N");
                }
            }
            catch (IOException) { return false; } // atomic lease replacement can race this read
            catch (UnauthorizedAccessException) { return false; }
            if (requested != session)
            {
                session = requested;
                readyCapture = null;
                signature = null;
                nextHeartbeat = 0;
                dirty = false;
                retryAt = 0;
                if (session != null)
                {
                    directory = Path.Combine(root, session);
                    Directory.CreateDirectory(directory);
                    // A fresh plugin instance may be reconnecting to the same launcher.
                    // Start after all previous events rather than overwriting them.
                    sequence = 0;
                    foreach (string file in Directory.GetFiles(directory, "*.event"))
                    {
                        int n;
                        if (int.TryParse(Path.GetFileNameWithoutExtension(file), out n)) sequence = Math.Max(sequence, n);
                    }
                }
            }
            if (!Active) return false;
            if (now >= nextHeartbeat)
            {
                nextHeartbeat = now + 2f;
                try { File.WriteAllText(Path.Combine(directory, "heartbeat"), "alive"); }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            string current = SceneSignature();
            if (current != signature || force)
            {
                signature = current;
                readyCapture = null;
                changedAt = now;
                retryAt = 0;
                dirty = true;
                Publish("loading", SceneManager.GetActiveScene().name);
            }
            if (!dirty || now < retryAt || (!force && now - changedAt < settleSeconds)) return false;
            if (LiveLink.FindCamera() == null) return false;
            dirty = false;
            return true;
        }

        // A race may be restarted without a different active scene name. Track
        // loaded scene handles and the player root, not merely a level string.
        private static string SceneSignature()
        {
            var value = new StringBuilder();
            value.Append(SceneManager.GetActiveScene().handle);
            for (int i = 0; i < SceneManager.sceneCount; i++)
            {
                Scene scene = SceneManager.GetSceneAt(i);
                if (scene.isLoaded) value.Append(':').Append(scene.handle);
            }
            GameObject player = GameObject.Find("Player(Clone)");
            value.Append('/').Append(player == null ? 0 : player.GetInstanceID());
            return value.ToString();
        }

        public void Ready(string capture)
        {
            if (!Active) return;
            readyCapture = Path.GetFileName(capture);
            Publish("capture", readyCapture);
        }
        public void Closed()
        {
            readyCapture = null;
            if (Active) Publish("waiting", "Game closed; waiting for Garfield Kart");
        }
        public void Failed(string message)
        {
            readyCapture = null;
            if (!Active) return;
            Publish("error", message);
            // Avoid retrying every frame on a broken or empty menu scene.
            dirty = true;
            retryAt = Time.realtimeSinceStartup + 15f;
        }
        private void Publish(string status, string detail)
        {
            try
            {
                // Immutable events with atomic rename: the host never reads a
                // partially written event, and all capture sidecars are closed
                // before Ready() publishes the filename.
                string target = Path.Combine(directory, (++sequence).ToString("D8") + ".event");
                string temporary = target + ".tmp";
                File.WriteAllText(temporary, status + "\n" + detail.Replace('\n', ' ').Replace('\r', ' ') + "\n", new UTF8Encoding(false));
                File.Move(temporary, target);
            }
            catch (Exception e) { log.LogWarning("Session event: " + e.Message); }
        }
    }
}
