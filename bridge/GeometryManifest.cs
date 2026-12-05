using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using UnityEngine;

namespace AlDente
{
    // Runtime identity and placement, even when Unity refuses vertex access.
    // Base64 strings keep tabs, newlines and unusual object names unambiguous.
    internal static class GeometryManifest
    {
        private static string Text(string value) { return Convert.ToBase64String(Encoding.UTF8.GetBytes(value ?? "")); }
        private static string Number(float value) { return value.ToString("R", CultureInfo.InvariantCulture); }
        private static string Numbers(IEnumerable<float> values)
        {
            var result = new List<string>();
            foreach (float value in values) result.Add(Number(value));
            return string.Join(",", result.ToArray());
        }
        private static string ObjectPath(Transform transform)
        {
            var parts = new List<string>();
            while (transform != null)
            {
                parts.Add(transform.name + "[" + transform.GetSiblingIndex() + "]");
                transform = transform.parent;
            }
            parts.Reverse();
            return string.Join("/", parts.ToArray());
        }
        // Conservative filter: do not infer sky geometry from object names or size.
        public static bool IsSky(Renderer renderer)
        {
            Material[] materials = renderer.sharedMaterials;
            if (materials.Length == 0) return false;
            foreach (Material material in materials)
                if (material == null || material.shader == null ||
                    !material.shader.name.StartsWith("Skybox/", StringComparison.OrdinalIgnoreCase)) return false;
            return true;
        }
        public static string Row(string status, Renderer renderer, Mesh mesh)
        {
            var counts = new List<string>();
            var colors = new List<float>();
            var shaders = new List<string>();
            Material[] materials = renderer.sharedMaterials;
            for (int sub = 0; sub < mesh.subMeshCount; sub++)
            {
                try { counts.Add(((int)mesh.GetTopology(sub)) + ":" + mesh.GetIndexCount(sub)); }
                catch { counts.Add("?:?"); }
                Material material = sub < materials.Length ? materials[sub] : null;
                Color color = SceneExporter.MaterialColor(material);
                colors.Add(color.r); colors.Add(color.g); colors.Add(color.b);
                shaders.Add(material != null && material.shader != null ? material.shader.name : "");
            }
            Matrix4x4 world = renderer.localToWorldMatrix;
            var matrix = new List<float>();
            for (int row = 0; row < 4; row++)
                for (int col = 0; col < 4; col++) matrix.Add(world[row, col]);
            Bounds bounds = mesh.bounds;
            return string.Join("\t", new string[] {
                status, renderer.GetInstanceID().ToString(CultureInfo.InvariantCulture), Text(ObjectPath(renderer.transform)),
                Text(mesh.name), mesh.vertexCount.ToString(CultureInfo.InvariantCulture),
                string.Join(",", counts.ToArray()), Numbers(new float[] { bounds.center.x, bounds.center.y, bounds.center.z, bounds.extents.x, bounds.extents.y, bounds.extents.z }),
                Numbers(matrix), Numbers(colors), Text(string.Join("|", shaders.ToArray()))
            });
        }
        public static void Save(string path, List<string> rows)
        {
            rows.Insert(0, "status\tid\tobject_b64\tmesh_b64\tvertices\tsubmeshes\tbounds\tmatrix\tcolors\tshaders_b64");
            File.WriteAllLines(path, rows.ToArray(), new UTF8Encoding(false));
        }
    }
}
