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
    // Stream deformed positions/normals only. UVs, colors and indices remain on
    // the native GPU. Poses are expressed in the captured anchor's space so
    // they can be combined with the coherent rigid-object stream without lagging
    // behind the kart's movement around the track.
    internal sealed class SkinStream : IDisposable
    {
        private const int MaxVertices = 32768, Chunk = 48;
        private sealed class Entry
        {
            public SkinnedMeshRenderer Renderer;
            public Transform Anchor;
            public Matrix4x4 CaptureAnchor;
            public int Slot, First;
            public int[] Sources;
            public bool Player;
            public Mesh Baked;
            public double NextSend;
        }
        private readonly List<Entry> candidates = new List<Entry>();
        private readonly List<Entry> active = new List<Entry>();
        private readonly ManualLogSource log;
        private readonly IPEndPoint destination;
        private readonly double interval;
        private readonly byte[] packet = new byte[44 + Chunk * 24];
        private readonly MemoryStream stream;
        private readonly BinaryWriter writer;
        private static readonly byte[] Magic = Encoding.ASCII.GetBytes("ALDSKIN1");
        private Socket socket;
        private int cursor;
        private bool warned;
        public SkinStream(int port, int rate, ManualLogSource log)
        {
            this.log = log;
            destination = new IPEndPoint(IPAddress.Loopback, port);
            interval = rate > 0 ? 1.0 / Math.Min(rate, 30) : double.PositiveInfinity;
            stream = new MemoryStream(packet, true);
            writer = new BinaryWriter(stream);
        }
        public void Record(SkinnedMeshRenderer renderer, int slot, int first, List<int> sources, bool player)
        {
            if (slot == 0 || sources.Count == 0 || sources.Count > MaxVertices || double.IsInfinity(interval)) return;
            Transform anchor = renderer.rootBone;
            candidates.Add(new Entry { Renderer=renderer, Anchor=anchor,
                CaptureAnchor=anchor != null ? anchor.localToWorldMatrix : renderer.localToWorldMatrix,
                Slot=slot, First=first, Sources=sources.ToArray(), Player=player });
        }
        public void Save(string path, byte[] token)
        {
            // Prefer the local player, then use the remaining bounded budget for AI.
            int total=0;
            foreach (bool player in new bool[] {true,false})
                foreach (Entry entry in candidates)
                    if (entry.Player==player && total+entry.Sources.Length<=MaxVertices)
                    {
                        entry.Baked=new Mesh(); entry.Baked.MarkDynamic(); active.Add(entry);
                        total+=entry.Sources.Length;
                    }
            using (var output = new StreamWriter(path+".skins",false,new UTF8Encoding(false)))
            {
                output.WriteLine("ALDSKIN1");
                output.WriteLine(BitConverter.ToString(token).Replace("-", "").ToLowerInvariant());
                output.WriteLine(active.Count.ToString(CultureInfo.InvariantCulture));
                foreach (Entry e in active)
                    output.WriteLine(string.Format(CultureInfo.InvariantCulture,"{0} {1} {2}",e.Slot,e.First,e.Sources.Length));
            }
            log.LogInfo("Live skin meshes: "+active.Count+"/"+candidates.Count+"; "+total+" vertices; UDP "+destination.Port);
            candidates.Clear();
            if (active.Count>0) { socket=new Socket(AddressFamily.InterNetwork,SocketType.Dgram,ProtocolType.Udp); socket.Blocking=false; socket.SendBufferSize=1024*1024; }
        }
        public void Tick(byte[] token, uint sequence, double now)
        {
            if (socket==null) return;
            // Spread animation traffic across game frames instead of sending
            // every character at once. A large single mesh may exceed the
            // soft burst budget; it must still be sent as one complete pose.
            int budget=4096;
            int count=active.Count;
            for(int i=0;i<count && budget>0;i++)
            {
                Entry e=active[cursor++];
                if(cursor>=count) cursor=0;
                if(now<e.NextSend || e.Renderer==null || !e.Renderer.enabled || !e.Renderer.gameObject.activeInHierarchy) continue;
                e.NextSend=now+interval;
                budget-=e.Sources.Length;
                try { Send(e,token,sequence); }
                catch(Exception ex) { if(!warned) {log.LogWarning("Live skin: "+ex.Message); warned=true;} }
            }
        }
        private void Send(Entry e, byte[] token, uint sequence)
        {
            e.Renderer.BakeMesh(e.Baked);
            Vector3[] positions=e.Baked.vertices, normals=e.Baked.normals;
            if(normals.Length!=positions.Length) return;
            Matrix4x4 anchor=e.Anchor!=null ? e.Anchor.localToWorldMatrix : e.Renderer.localToWorldMatrix;
            Matrix4x4 toCapture=e.CaptureAnchor*anchor.inverse*e.Renderer.localToWorldMatrix;
            Matrix4x4 normalMatrix=toCapture.inverse.transpose;
            for(int start=0;start<e.Sources.Length;start+=Chunk)
            {
                int n=Math.Min(Chunk,e.Sources.Length-start);
                stream.Position=0;
                writer.Write(Magic); writer.Write(token); writer.Write(sequence); writer.Write((uint)e.Slot);
                writer.Write((uint)e.Sources.Length); writer.Write((uint)start); writer.Write((uint)n);
                for(int i=0;i<n;i++)
                {
                    int source=e.Sources[start+i];
                    if(source<0 || source>=positions.Length) return;
                    Write(toCapture.MultiplyPoint3x4(positions[source]));
                    Write(normalMatrix.MultiplyVector(normals[source]).normalized);
                }
                socket.SendTo(packet,0,44+n*24,SocketFlags.None,destination);
            }
        }
        private void Write(Vector3 v) { writer.Write(v.x); writer.Write(v.y); writer.Write(-v.z); }
        public void Clear()
        {
            if(socket!=null) {socket.Close();socket=null;}
            foreach(Entry e in active) if(e.Baked!=null) UnityEngine.Object.Destroy(e.Baked);
            active.Clear(); candidates.Clear(); cursor=0; warned=false;
        }
        public void Dispose() { Clear();writer.Dispose();stream.Dispose(); }
    }
}
