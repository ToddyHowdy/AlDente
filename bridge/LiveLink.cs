using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using UnityEngine;
using UnityEngine.SceneManagement;
using BepInEx.Logging;

namespace AlDente
{
    // One session is tied to one F8 capture. Never send a new track's camera
    // to the old track's geometry. The viewer accepts only this capture ID.
    internal sealed class LiveLink : IDisposable
    {
        private readonly ManualLogSource log;
        private readonly IPEndPoint destination;
        private readonly double interval;
        private readonly byte[] packet = new byte[116];
        private static readonly byte[] Magic = Encoding.ASCII.GetBytes("ALDLIVE2");
        private readonly MemoryStream stream;
        private readonly BinaryWriter writer;
        private readonly DynamicObjects objects;
        private readonly SkinStream skins;
        private readonly HashSet<Renderer> excludedPlayerLods = new HashSet<Renderer>();
        private readonly List<string> excludedRenderers = new List<string>();
        private Socket socket;
        private byte[] token;
        private int sceneHandle;
        private Transform player;
        private bool hadPlayer, warned;
        private uint sequence;
        private double nextSend;
        internal readonly List<int[]> PlayerRanges = new List<int[]>();
        private Vector3 playerPosition, playerForward, playerUp;

        public LiveLink(int port, int rate, ManualLogSource log, int skinRate = 12)
        {
            this.log = log;
            destination = new IPEndPoint(IPAddress.Loopback, Math.Max(1, Math.Min(65535, port)));
            interval = 1.0 / Math.Max(1, Math.Min(240, rate));
            stream = new MemoryStream(packet, true);
            writer = new BinaryWriter(stream);
            objects = new DynamicObjects(log);
            skins = new SkinStream(destination.Port == 65535 ? 1 : destination.Port + 1, skinRate, log);
        }

        public void BeginCapture()
        {
            Stop();
            token = Guid.NewGuid().ToByteArray();
            sceneHandle = SceneManager.GetActiveScene().handle;
            GameObject root = GameObject.Find("Player(Clone)");
            player = root != null ? root.transform : null;
            hadPlayer = player != null;
            if (hadPlayer)
            {
                playerPosition = ConvertAxes(player.position);
                playerForward = ConvertAxes(player.forward);
                playerUp = ConvertAxes(player.up);
            }
            PlayerRanges.Clear();
            objects.Clear();
            skins.Clear();
            excludedPlayerLods.Clear();
            excludedRenderers.Clear();
            if (player != null) ChoosePlayerLods();
        }

        // The player is close to the camera. Pick one active LOD per group,
        // preferring the highest detail; capturing every enabled LOD can draw
        // alternate versions of the same model on top of each other.
        private void ChoosePlayerLods()
        {
            foreach (LODGroup group in player.GetComponentsInChildren<LODGroup>(true))
            {
                if (!group.enabled || !group.gameObject.activeInHierarchy) continue;
                LOD[] lods = group.GetLODs();
                var chosen = new HashSet<Renderer>();
                foreach (LOD lod in lods)
                {
                    foreach (Renderer renderer in lod.renderers)
                        if (renderer != null && renderer.enabled && renderer.gameObject.activeInHierarchy &&
                            renderer.shadowCastingMode != UnityEngine.Rendering.ShadowCastingMode.ShadowsOnly)
                            chosen.Add(renderer);
                    if (chosen.Count != 0) break;
                }
                if (chosen.Count == 0) continue;
                foreach (LOD lod in lods)
                    foreach (Renderer renderer in lod.renderers)
                        if (renderer != null && renderer.transform.IsChildOf(player) && !chosen.Contains(renderer))
                            excludedPlayerLods.Add(renderer);
            }
        }

        public bool ExcludeRenderer(Renderer renderer)
        {
            string reason = renderer.shadowCastingMode == UnityEngine.Rendering.ShadowCastingMode.ShadowsOnly
                ? "shadow-only" : excludedPlayerLods.Contains(renderer) ? "alternate-player-lod" : null;
            if (reason == null) return false;
            excludedRenderers.Add(reason + "\t" + renderer.name);
            return true;
        }

        public void RecordObject(Renderer renderer, int first, int count, int firstVertex = 0, List<int> sources = null)
        {
            bool isPlayer = player != null &&
                (renderer.transform == player || renderer.transform.IsChildOf(player));
            if (isPlayer && count > 0)
                PlayerRanges.Add(new int[] { first, count });
            int slot = objects.Record(renderer, first, count, isPlayer);
            var skin = renderer as SkinnedMeshRenderer;
            if (skin != null && sources != null) skins.Record(skin, slot, firstVertex, sources, isPlayer);
        }

        public void FinishCapture(string path)
        {
            if (token == null) return;
            string sidecar = path + ".live";
            using (var output = new StreamWriter(sidecar, false, new UTF8Encoding(false)))
            {
                output.WriteLine("ALDLIVE1");
                output.WriteLine(BitConverter.ToString(token).Replace("-", "").ToLowerInvariant());
                bool includePlayer = hadPlayer && PlayerRanges.Count > 0;
                output.WriteLine(includePlayer ? "1" : "0");
                if (includePlayer)
                {
                    output.WriteLine(VectorText(playerPosition) + " " + VectorText(playerForward) + " " + VectorText(playerUp));
                    output.WriteLine(PlayerRanges.Count.ToString(CultureInfo.InvariantCulture));
                    foreach (int[] range in PlayerRanges)
                        output.WriteLine(range[0].ToString(CultureInfo.InvariantCulture) + " " + range[1].ToString(CultureInfo.InvariantCulture));
                }
            }
            objects.Save(path, token);
            skins.Save(path, token);
            File.WriteAllLines(path + ".excluded-renderers.tsv", excludedRenderers.ToArray());
            log.LogInfo("Excluded shadow-only / alternate player LOD renderers: " + excludedRenderers.Count);
            sequence = 0;
            nextSend = 0;
            warned = false;
            // Nonblocking UDP is deliberately fire-and-forget: the game must
            // never wait for the viewer, even if the viewer is not running.
            socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
            socket.Blocking = false;
            log.LogInfo("Live capture ready: UDP 127.0.0.1:" + destination.Port +
                "; coherent snapshots V2; player ranges: " + PlayerRanges.Count);
        }

        public void Tick()
        {
            if (socket == null) return;
            if (SceneManager.GetActiveScene().handle != sceneHandle || (hadPlayer && player == null))
            {
                Stop();
                log.LogInfo("Live capture expired; waiting for session recapture or F8.");
                return;
            }
            double now = Time.realtimeSinceStartup;
            if (now < nextSend) return;
            nextSend = now + interval;
            Camera camera = FindCamera();
            if (camera == null || camera.orthographic) return;
            try
            {
                stream.Position = 0;
                writer.Write(Magic);
                writer.Write(token);
                uint frameSequence = sequence++;
                writer.Write(frameSequence);
                bool sendPlayer = player != null && PlayerRanges.Count > 0;
                writer.Write(sendPlayer ? 1u : 0u);
                WriteVector(camera.transform.position);
                WriteVector(camera.transform.forward);
                WriteVector(camera.transform.up);
                writer.Write(camera.fieldOfView);
                writer.Write(camera.nearClipPlane);
                writer.Write(camera.farClipPlane);
                WriteVector(sendPlayer ? player.position : Vector3.zero);
                WriteVector(sendPlayer ? player.forward : Vector3.zero);
                WriteVector(sendPlayer ? player.up : Vector3.zero);
                socket.SendTo(packet, destination);
                objects.Send(socket, destination, token, frameSequence);
                skins.Tick(token, frameSequence, now);
            }
            catch (Exception e)
            {
                if (!warned) { log.LogWarning("Live UDP: " + e.Message); warned = true; }
            }
        }

        internal static Camera FindCamera()
        {
            Camera camera = Camera.main;
            if (camera != null && camera.enabled && !camera.orthographic) return camera;
            foreach (Camera candidate in Camera.allCameras)
                if (candidate.enabled && !candidate.orthographic) return candidate;
            return null;
        }
        private static Vector3 ConvertAxes(Vector3 v) { return new Vector3(v.x, v.y, -v.z); }
        private void WriteVector(Vector3 v)
        {
            v = ConvertAxes(v);
            writer.Write(v.x); writer.Write(v.y); writer.Write(v.z);
        }
        private static string VectorText(Vector3 v)
        {
            return string.Format(CultureInfo.InvariantCulture, "{0:R} {1:R} {2:R}", v.x, v.y, v.z);
        }
        public void Stop()
        {
            if (socket != null) { socket.Close(); socket = null; }
            token = null;
            player = null;
            hadPlayer = false;
            objects.Clear();
            skins.Clear();
            excludedPlayerLods.Clear();
            excludedRenderers.Clear();
        }
        public void Dispose() { Stop(); objects.Dispose(); skins.Dispose(); writer.Dispose(); stream.Dispose(); }
    }
}
