using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using UnityEngine;
using BepInEx.Logging;

namespace AlDente
{
    // Each renderer owns one stable slot for the lifetime of an F8 capture.
    // Exported vertices are in world space, so send current * inverse(capture),
    // not the absolute object transform. This also handles parented wheels.
    internal sealed class DynamicObjects
    {
        private const int MaxObjects = 4096;
        private const int RecordsPerPacket = 16;
        private static readonly byte[] Magic = Encoding.ASCII.GetBytes("ALDOBJ02");
        private sealed class Entry
        {
            public Renderer Renderer;
            public int InstanceId, First, Count;
            public bool Player, UseSkinAnchor;
            public Transform SkinAnchor;
            public Matrix4x4 CaptureMatrix, InverseCapture;
        }
        private readonly List<Entry> entries = new List<Entry>();
        private readonly byte[] packet = new byte[32 + RecordsPerPacket * 72];
        private readonly MemoryStream stream;
        private readonly BinaryWriter writer;
        private readonly ManualLogSource log;
        private bool limitWarning;

        public DynamicObjects(ManualLogSource log)
        {
            this.log = log;
            stream = new MemoryStream(packet, true);
            writer = new BinaryWriter(stream);
        }
        public void Clear() { entries.Clear(); limitWarning = false; }
        public void Dispose() { Clear(); writer.Dispose(); stream.Dispose(); }

        public int Record(Renderer renderer, int first, int count, bool player)
        {
            // Combined batches have shared, already-transformed vertices.
            // Treat them as static instead of moving a whole batch per object.
            if (renderer.isPartOfStaticBatch) return 0;
            if (entries.Count >= MaxObjects)
            {
                if (!limitWarning) { log.LogWarning("Dynamic object limit reached; remaining meshes stay static."); limitWarning = true; }
                return 0;
            }
            // BakeMesh vertices are captured in world space. A skinned renderer's
            // transform may stay at the rig origin while the root bone follows
            // the chassis. Follow the skeleton root for this rigid approximation.
            var skin = renderer as SkinnedMeshRenderer;
            Transform anchor = skin != null ? skin.rootBone : null;
            Matrix4x4 matrix = anchor != null ? anchor.localToWorldMatrix : renderer.localToWorldMatrix;
            if (!Usable(matrix)) return 0;
            entries.Add(new Entry { Renderer = renderer, InstanceId = renderer.GetInstanceID(),
                First = first, Count = count, Player = player, UseSkinAnchor = anchor != null, SkinAnchor = anchor, CaptureMatrix = matrix, InverseCapture = matrix.inverse });
            return entries.Count;
        }

        public void Save(string path, byte[] token)
        {
            using (var output = new StreamWriter(path + ".objects", false, new UTF8Encoding(false)))
            {
                output.WriteLine("ALDOBJ01");
                output.WriteLine(BitConverter.ToString(token).Replace("-", "").ToLowerInvariant());
                output.WriteLine(entries.Count.ToString(CultureInfo.InvariantCulture));
                for (int i = 0; i < entries.Count; i++)
                {
                    Entry e = entries[i];
                    output.WriteLine(string.Format(CultureInfo.InvariantCulture, "{0} {1} {2} {3} {4}",
                        i + 1, e.InstanceId, e.First, e.Count, e.Player ? 1 : 0));
                }
            }
            log.LogInfo("Dynamic objects registered: " + entries.Count);
        }

        private static bool Usable(Matrix4x4 m)
        {
            for (int c = 0; c < 4; c++)
                for (int r = 0; r < 4; r++)
                    if (float.IsNaN(m[r,c]) || float.IsInfinity(m[r,c]) || Mathf.Abs(m[r,c]) > 1e7f) return false;
            float determinant = m.determinant;
            return !float.IsNaN(determinant) && !float.IsInfinity(determinant) && Mathf.Abs(determinant) > 1e-10f;
        }
        private static bool Changed(Matrix4x4 a, Matrix4x4 b)
        {
            for (int c = 0; c < 4; c++)
                for (int r = 0; r < 4; r++)
                    if (Mathf.Abs(a[r,c] - b[r,c]) > 0.00001f) return true;
            return false;
        }
        private void BeginPacket(byte[] token, uint sequence)
        {
            stream.Position = 0;
            writer.Write(Magic); writer.Write(token); writer.Write(sequence); writer.Write(0u);
        }
        private void Flush(Socket socket, IPEndPoint destination, int count)
        {
            if (count == 0) return;
            stream.Position = 28;
            writer.Write((uint)count);
            socket.SendTo(packet, 0, 32 + count * 72, SocketFlags.None, destination);
        }
        public void Send(Socket socket, IPEndPoint destination, byte[] token, uint sequence)
        {
            int count = 0;
            BeginPacket(token, sequence);
            for (int i = 0; i < entries.Count; i++)
            {
                Entry e = entries[i];
                bool visible = e.Renderer != null && e.Renderer.enabled && e.Renderer.gameObject.activeInHierarchy &&
                    e.Renderer.shadowCastingMode != UnityEngine.Rendering.ShadowCastingMode.ShadowsOnly &&
                    (!e.UseSkinAnchor || e.SkinAnchor != null);
                Matrix4x4 delta = Matrix4x4.identity;
                if (visible)
                {
                    Matrix4x4 current = e.UseSkinAnchor ? e.SkinAnchor.localToWorldMatrix : e.Renderer.localToWorldMatrix;
                    if (Changed(current, e.CaptureMatrix)) delta = current * e.InverseCapture;
                    if (!Usable(delta)) { visible = false; delta = Matrix4x4.identity; }
                }
                // A complete snapshot lets the receiver publish camera and all
                // object poses together. A lost datagram cannot leave one wheel
                // stranded at an older pose; the next complete frame repairs it.
                writer.Write((uint)(i + 1)); writer.Write(visible ? 1u : 0u);
                // Convert Unity world-space delta into the reflected Vulkan
                // coordinates: S * delta * S, S = diag(1,1,-1,1).
                // Column-major order is shared with GLSL and GLM.
                for (int c = 0; c < 4; c++)
                    for (int r = 0; r < 4; r++)
                        writer.Write(delta[r,c] * ((r == 2) != (c == 2) ? -1f : 1f));
                if (++count == RecordsPerPacket)
                {
                    Flush(socket, destination, count);
                    count = 0; BeginPacket(token, sequence);
                }
            }
            Flush(socket, destination, count);
        }
    }
}
