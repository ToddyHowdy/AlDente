using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using BepInEx.Logging;
using UnityEngine;

namespace AlDente
{
    // The disk protocol is documented in docs/format.md. No Unity DLLs or
    // game assets are distributed with this project.
    internal static class SceneExporter
    {
        private const int MaxVertices = 8000000;
        private const int MaxIndices = 24000000;
        private struct Vertex
        {
            public Vector3 Position, Normal;
            public Color Color;
            public Vector2 UV, LightUV;
        }

        public static void Capture(string path, bool includeBatched, ManualLogSource log, LiveLink live = null)
        {
            var vertices = new List<Vertex>();
            var indices = new List<uint>();
            int exported = 0, unreadable = 0, batched = 0, failed = 0, skinned = 0, filtered = 0;
            var manifest = new List<string>();
            var materialCapture = new MaterialCapture(path, log);
            // MeshFilters, not colliders: this captures visible render geometry.
            foreach (MeshFilter filter in UnityEngine.Object.FindObjectsOfType<MeshFilter>())
            {
                MeshRenderer renderer = filter.GetComponent<MeshRenderer>();
                Mesh mesh = filter.sharedMesh;
                if (renderer == null || !renderer.enabled || mesh == null) continue;
                if (live != null && live.ExcludeRenderer(renderer)) continue;
                if (renderer.shadowCastingMode == UnityEngine.Rendering.ShadowCastingMode.ShadowsOnly) continue;
                if (GeometryManifest.IsSky(renderer)) { filtered++; manifest.Add(GeometryManifest.Row("sky", renderer, mesh)); continue; }
                if (renderer.isPartOfStaticBatch && !includeBatched) { batched++; materialCapture.AddDeferred(renderer, mesh); manifest.Add(GeometryManifest.Row("batch", renderer, mesh)); continue; }
                if (!mesh.isReadable) { unreadable++; materialCapture.AddDeferred(renderer, mesh); manifest.Add(GeometryManifest.Row(renderer.isPartOfStaticBatch ? "batch" : "recover", renderer, mesh)); if (live != null) live.RecordObject(renderer, 0, 0); continue; }
                int oldVertices = vertices.Count, oldIndices = indices.Count, oldMaterials = materialCapture.Count;
                try
                {
                    AppendMesh(renderer, mesh, vertices, indices, materialCapture);
                    if (indices.Count > oldIndices)
                    {
                        manifest.Add(GeometryManifest.Row(renderer.isPartOfStaticBatch ? "batch-experimental" : "native", renderer, mesh));
                        if (live != null) live.RecordObject(renderer, oldIndices, indices.Count - oldIndices);
                        exported++;
                    }
                    else manifest.Add(GeometryManifest.Row("empty", renderer, mesh));
                }
                catch (Exception exception)
                {
                    // A broken object must not corrupt the rest of the capture.
                    vertices.RemoveRange(oldVertices, vertices.Count - oldVertices);
                    indices.RemoveRange(oldIndices, indices.Count - oldIndices);
                    materialCapture.Rollback(oldMaterials);
                    failed++;
                    manifest.Add(GeometryManifest.Row("failed", renderer, mesh));
                    if (failed <= 10) log.LogWarning(filter.name + ": " + exception.Message);
                }
            }
            // Bake the current pose, rather than exporting a character in its bind pose.
            foreach (SkinnedMeshRenderer renderer in UnityEngine.Object.FindObjectsOfType<SkinnedMeshRenderer>())
            {
                if (!renderer.enabled || renderer.sharedMesh == null) continue;
                if (live != null && live.ExcludeRenderer(renderer)) continue;
                if (renderer.shadowCastingMode == UnityEngine.Rendering.ShadowCastingMode.ShadowsOnly) continue;
                Mesh baked = new Mesh();
                int oldVertices = vertices.Count, oldIndices = indices.Count, oldMaterials = materialCapture.Count;
                try
                {
                    renderer.BakeMesh(baked);
                    var sources = new List<int>();
                    AppendMesh(renderer, baked, vertices, indices, materialCapture, sources);
                    if (indices.Count == oldIndices) throw new InvalidDataException("Empty baked mesh");
                    manifest.Add(GeometryManifest.Row("skinned", renderer, renderer.sharedMesh));
                    if (live != null) live.RecordObject(renderer, oldIndices, indices.Count - oldIndices, oldVertices, sources);
                    skinned++;
                }
                catch (Exception exception)
                {
                    vertices.RemoveRange(oldVertices, vertices.Count - oldVertices);
                    indices.RemoveRange(oldIndices, indices.Count - oldIndices);
                    materialCapture.Rollback(oldMaterials);
                    failed++;
                    manifest.Add(GeometryManifest.Row("skin-failed", renderer, renderer.sharedMesh));
                    log.LogWarning(renderer.name + ": bake failed: " + exception.Message);
                }
                finally { UnityEngine.Object.Destroy(baked); }
            }
            GeometryManifest.Save(path + ".meshes.tsv", manifest);
            materialCapture.Save();
            try { LightingCapture.Save(path, log); }
            catch (Exception e) { log.LogWarning("Scene lighting: " + e.Message); }
            log.LogInfo(string.Format("Capture: {0} meshes, {1} skinned, {2} vertices, {3} triangles; skipped {4} unreadable, {5} static-batched, {6} failed, {7} sky.",
                exported, skinned, vertices.Count, indices.Count / 3, unreadable, batched, failed, filtered));
            // An empty base capture is allowed here: the offline merger can populate it.
            Camera camera = Camera.main;
            if (camera == null)
                foreach (Camera candidate in Camera.allCameras)
                    if (candidate.enabled) { camera = candidate; break; }
            string temporary = path + ".tmp";
            try
            {
                using (var stream = File.Create(temporary))
                using (var writer = new BinaryWriter(stream))
                {
                    writer.Write(Encoding.ASCII.GetBytes("ALDENTE1"));
                    writer.Write(1u);
                    writer.Write((uint)vertices.Count);
                    writer.Write((uint)indices.Count);
                    writer.Write(camera != null ? 1u : 0u);
                    WriteVector(writer, camera != null ? ConvertAxes(camera.transform.position) : Vector3.zero);
                    WriteVector(writer, camera != null ? ConvertAxes(camera.transform.forward) : Vector3.zero);
                    foreach (Vertex vertex in vertices)
                    {
                        WriteVector(writer, vertex.Position);
                        WriteVector(writer, vertex.Normal);
                        writer.Write(vertex.Color.r); writer.Write(vertex.Color.g); writer.Write(vertex.Color.b);
                        writer.Write(vertex.UV.x); writer.Write(vertex.UV.y);
                    }
                    foreach (uint index in indices) writer.Write(index);
                }
                // Keep the legacy geometry format byte-compatible. UV2 is an optional sidecar.
                using (var writer = new BinaryWriter(File.Create(path + ".lightuv")))
                {
                    writer.Write(Encoding.ASCII.GetBytes("ALDUV2V1"));
                    writer.Write((uint)vertices.Count);
                    foreach (Vertex vertex in vertices) { writer.Write(vertex.LightUV.x); writer.Write(vertex.LightUV.y); }
                }
                File.Move(temporary, path);
                log.LogInfo("Saved " + path);
            }
            finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }

        private static void AppendMesh(Renderer renderer, Mesh mesh,
            List<Vertex> vertices, List<uint> indices, MaterialCapture materialCapture, List<int> sources = null)
        {
            Vector3[] positions = mesh.vertices;
            Vector3[] normals = mesh.normals;
            Vector2[] uvs = mesh.uv;
            Vector2[] lightUVs = mesh.uv2;
            Vector4 lightST = renderer.lightmapScaleOffset;
            Color[] vertexColors = mesh.colors;
            Material[] materials = renderer.sharedMaterials;
            Matrix4x4 world = renderer.localToWorldMatrix;
            Matrix4x4 normalMatrix = world.inverse.transpose;
            // Reflection changes the winding; a mirrored transform changes it again.
            bool reverse = world.determinant >= 0f;
            for (int sub = 0; sub < mesh.subMeshCount; sub++)
            {
                if (mesh.GetTopology(sub) != MeshTopology.Triangles) continue;
                int[] triangles = mesh.GetIndices(sub);
                if (triangles.Length == 0) continue;
                int firstIndex = indices.Count;
                if (triangles.Length % 3 != 0) throw new InvalidDataException("Invalid triangle count");
                if ((long)indices.Count + triangles.Length > MaxIndices) throw new InvalidDataException("Index limit reached");
                Material material = sub < materials.Length ? materials[sub] : null;
                Color color = MaterialColor(material);
                bool terrain = MaterialCapture.IsTerrain(material);
                // Remap each submesh separately so materials can have different colors.
                var remap = new Dictionary<int, uint>();
                foreach (int source in triangles)
                {
                    if (source < 0 || source >= positions.Length) throw new InvalidDataException("Invalid mesh index");
                    if (remap.ContainsKey(source)) continue;
                    if (vertices.Count >= MaxVertices) throw new InvalidDataException("Vertex limit reached");
                    Vector3 p = ConvertAxes(world.MultiplyPoint3x4(positions[source]));
                    Vector3 n = normals.Length == positions.Length ? ConvertAxes(normalMatrix.MultiplyVector(normals[source]).normalized) : Vector3.zero;
                    Vector2 uv = uvs.Length == positions.Length ? uvs[source] : Vector2.zero;
                    if (!Finite(p.x) || !Finite(p.y) || !Finite(p.z) || !Finite(n.x) || !Finite(n.y) || !Finite(n.z) || !Finite(uv.x) || !Finite(uv.y))
                        throw new InvalidDataException("Non-finite vertex data");
                    Vector2 lightUV = new Vector2(-1, -1);
                    if (lightUVs.Length == positions.Length)
                    {
                        Vector2 uv2 = lightUVs[source];
                        // Static-batch UVs are normally already atlas-space.
                        if (!renderer.isPartOfStaticBatch)
                            uv2 = new Vector2(uv2.x * lightST.x + lightST.z, uv2.y * lightST.y + lightST.w);
                        if (Finite(uv2.x) && Finite(uv2.y) && uv2.x >= -.001f && uv2.x <= 1.001f && uv2.y >= -.001f && uv2.y <= 1.001f)
                            lightUV = new Vector2(Mathf.Clamp01(uv2.x), Mathf.Clamp01(uv2.y));
                    }
                    remap.Add(source, (uint)vertices.Count);
                    if (sources != null) sources.Add(source);
                    vertices.Add(new Vertex { Position = p, Normal = n, Color = terrain ? (vertexColors.Length == positions.Length ? vertexColors[source] : Color.green) : color, UV = uv, LightUV = lightUV });
                }
                for (int i = 0; i < triangles.Length; i += 3)
                {
                    indices.Add(remap[triangles[i]]);
                    indices.Add(remap[triangles[i + (reverse ? 2 : 1)]]);
                    indices.Add(remap[triangles[i + (reverse ? 1 : 2)]]);
                }
                materialCapture.Add(renderer, sub, sub, firstIndex, triangles.Length);
            }
        }

        internal static Color MaterialColor(Material material)
        {
            Color color = new Color(0.65f, 0.72f, 0.8f);
            if (material != null && material.HasProperty("_Color")) color = material.GetColor("_Color");
            if (!Finite(color.r) || !Finite(color.g) || !Finite(color.b)) return Color.gray;
            return new Color(Mathf.Clamp01(color.r), Mathf.Clamp01(color.g), Mathf.Clamp01(color.b));
        }
        private static bool Finite(float value) { return !float.IsNaN(value) && !float.IsInfinity(value); }
        private static Vector3 ConvertAxes(Vector3 v) { return new Vector3(v.x, v.y, -v.z); }
        private static void WriteVector(BinaryWriter writer, Vector3 v) { writer.Write(v.x); writer.Write(v.y); writer.Write(v.z); }
    }
}
