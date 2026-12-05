using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using BepInEx.Logging;
using UnityEngine;

namespace AlDente
{
    // Material records are separate from ALDENTE1 so old geometry captures remain valid.
    // Texture rows are stored bottom-to-top, matching Unity's UV origin.
    internal sealed class MaterialCapture
    {
        private readonly string path;
        private readonly ManualLogSource log;
        private readonly Dictionary<int, int> textures = new Dictionary<int, int>();
        private readonly Dictionary<int, int> dataTextures = new Dictionary<int, int>();
        private readonly List<string> rows = new List<string>();
        private int nextTexture = 1;
        private readonly Dictionary<int, int> lightmapTextures = new Dictionary<int, int>();
        private int CaptureLightmap(Renderer renderer)
        {
            int index = renderer.lightmapIndex;
            LightmapData[] maps = LightmapSettings.lightmaps;
            if (maps == null || index < 0 || index >= maps.Length || maps[index] == null || maps[index].lightmapColor == null)
                return 0;
            Texture2D source = maps[index].lightmapColor;
            int key = source.GetInstanceID(), id;
            if (lightmapTextures.TryGetValue(key, out id)) return id;
            id = 0;
            try
            {
                Directory.CreateDirectory(path + ".textures");
                LightingCapture.ExportAtlas(source, Path.Combine(path + ".textures", I(nextTexture) + ".rgba"), log);
                id = nextTexture++;
            }
            catch (Exception e) { log.LogWarning("Lightmap " + source.name + ": " + e.Message); }
            lightmapTextures[key] = id;
            return id;
        }
        private static readonly string[] AlbedoNames = { "_MainTex", "_BaseMap", "_BaseColorMap", "_DiffuseTex", "_Diffuse", "_AlbedoTex", "_Albedo", "_BaselayerRGB", "_MainTexure" };

        // Unknown shader properties are only selected if their names suggest color.
        // Never substitute normals, lightmaps, blend weights, or other data maps.
        private static int ColorScore(string property)
        {
            string n = property.ToLowerInvariant();
            foreach (string part in new[] { "normal", "bump", "mask", "spec", "rough", "metal", "gloss", "lightmap", "shadow", "occlusion", "height", "depth", "emiss", "detail", "blend", "splat", "control", "alpha", "noise", "lut", "reflect", "cube" })
                if (n.Contains(part)) return 0;
            for (int i = 0; i < AlbedoNames.Length; ++i)
                if (property == AlbedoNames[i]) return 100 - i;
            foreach (string part in new[] { "albedo", "diffuse", "basecolor", "basecolour", "colormap", "colourmap", "colortex", "colourtex", "basetex", "difftex", "diffmap" })
                if (n.Contains(part)) return 50;
            return 0;
        }
        private static bool IsPlaceholder(Texture source)
        {
            // Unity's built-in white/black/gray textures are not useful albedo.
            return source == Texture2D.whiteTexture || source == Texture2D.blackTexture ||
                (source.width <= 2 && source.height <= 2 &&
                    (source.name == "white" || source.name == "black" || source.name == "gray"));
        }
        private sealed class Candidate
        {
            public string Property;
            public Texture2D Texture;
            public int Score;
        }
        private List<Candidate> FindCandidates(Material material, out string properties)
        {
            var candidates = new List<Candidate>();
            var inventory = new List<string>();
            foreach (string property in material.GetTexturePropertyNames())
            {
                Texture source = material.GetTexture(property);
                if (source == null) { inventory.Add(property + "=<null>"); continue; }
                bool placeholder = IsPlaceholder(source);
                inventory.Add(property + "=" + source.name + " (" + source.width + "x" + source.height + ")" +
                    (placeholder ? " [placeholder]" : ""));
                Texture2D image = source as Texture2D;
                int score = ColorScore(property);
                if (image != null && !placeholder && score > 0)
                    candidates.Add(new Candidate { Property = property, Texture = image, Score = score });
            }
            properties = string.Join("; ", inventory.ToArray());
            candidates.Sort(delegate(Candidate a, Candidate b) {
                int order = b.Score.CompareTo(a.Score);
                return order != 0 ? order : string.CompareOrdinal(a.Property, b.Property);
            });
            // Multiple equally plausible custom color layers need a shader-specific rule.
            if (candidates.Count >= 2 && candidates[0].Score == 50 && candidates[1].Score == 50)
                candidates.RemoveAll(delegate(Candidate c) { return c.Score == 50; });
            return candidates;
        }
        public int Count { get { return rows.Count; } }
        public MaterialCapture(string capture, ManualLogSource logger) { path = capture; log = logger; }
        public void Rollback(int count) { rows.RemoveRange(count, rows.Count - count); }
        private static string F(float value) { return value.ToString("R", CultureInfo.InvariantCulture); }
        private static string I(int value) { return value.ToString(CultureInfo.InvariantCulture); }
        private static string Clean(string value) { return Convert.ToBase64String(Encoding.UTF8.GetBytes(value ?? "")); }

        // Read back compressed or non-readable textures via a temporary RGBA target.
        // Never modify the game's texture or leave its render target active.
        private int ExportTexture(Texture source, bool linearData = false)
        {
            if (!(source is Texture2D)) return 0;
            int key = source.GetInstanceID(), id;
            var cache = linearData ? dataTextures : textures;
            if (cache.TryGetValue(key, out id)) return id;
            id = 0;
            RenderTexture target = null, previous = RenderTexture.active;
            Texture2D copy = null;
            bool previousSrgbWrite = GL.sRGBWrite;
            try
            {
                if (source.width < 1 || source.height < 1 || source.width > 8192 || source.height > 8192)
                    throw new InvalidDataException("Texture dimensions outside capture limits");
                // Color goes to an sRGB target; noise and normals use a linear target.
                target = RenderTexture.GetTemporary(source.width, source.height, 0, RenderTextureFormat.ARGB32,
                    linearData ? RenderTextureReadWrite.Linear : RenderTextureReadWrite.sRGB);
                GL.sRGBWrite = !linearData && QualitySettings.activeColorSpace == ColorSpace.Linear;
                Graphics.Blit(source, target);
                RenderTexture.active = target;
                copy = new Texture2D(source.width, source.height, TextureFormat.RGBA32, false, linearData);
                copy.ReadPixels(new Rect(0, 0, source.width, source.height), 0, 0, false);
                Color32[] pixels = copy.GetPixels32();
                Directory.CreateDirectory(path + ".textures");
                string file = Path.Combine(path + ".textures", I(nextTexture) + ".rgba");
                using (var writer = new BinaryWriter(File.Create(file)))
                {
                    writer.Write((uint)source.width); writer.Write((uint)source.height);
                    // A single write is substantially faster than per-channel BinaryWriter calls.
                    byte[] rgba = new byte[checked(pixels.Length * 4)];
                    for (int p = 0; p < pixels.Length; ++p)
                    {
                        int offset = p * 4;
                        rgba[offset] = pixels[p].r; rgba[offset + 1] = pixels[p].g;
                        rgba[offset + 2] = pixels[p].b; rgba[offset + 3] = pixels[p].a;
                    }
                    writer.Write(rgba);
                }
                id = nextTexture++;
                log.LogInfo("Texture " + id + ": " + source.name + " (" + source.width + "x" + source.height + ")");
            }
            catch (Exception e) { log.LogWarning("Texture " + source.name + ": " + e.Message); }
            finally
            {
                GL.sRGBWrite = previousSrgbWrite;
                RenderTexture.active = previous;
                if (copy != null) UnityEngine.Object.Destroy(copy);
                if (target != null) RenderTexture.ReleaseTemporary(target);
            }
            cache[key] = id;
            return id;
        }

        // The game uses RGB vertex weights to blend these three terrain layers.
        internal static bool IsTerrain(Material material)
        {
            return material != null && material.shader != null &&
                (material.shader.name.StartsWith("GKHD/VertexColorBlendTriplanar", StringComparison.Ordinal) ||
                 material.shader.name.StartsWith("GKHD/VertexColorBlendTexure", StringComparison.Ordinal) ||
                 material.shader.name.StartsWith("GKHD/VertexColorBlendTexture", StringComparison.Ordinal));
        }
        private int TerrainLayer(Material material, bool triplanar, string[] aliases,
            out Vector4 transform, out string selectedProperty)
        {
            transform = new Vector4(1, 1, 0, 0);
            selectedProperty = "";
            // Shader variants disagree about underscores and property spellings.
            foreach (string property in aliases)
            {
                if (!material.HasProperty(property)) continue;
                Texture source = material.GetTexture(property);
                if (!(source is Texture2D) || IsPlaceholder(source)) continue;
                int id = ExportTexture(source);
                if (id == 0) continue;
                Vector2 scale = material.GetTextureScale(property);
                Vector2 offset = material.GetTextureOffset(property);
                // The old preview default applies only to world-space projection.
                // UV terrain must retain its authored UVs and default unit scale.
                if (triplanar && scale == Vector2.one) scale = new Vector2(.1f, .1f);
                transform = new Vector4(scale.x, scale.y, offset.x, offset.y);
                selectedProperty = property;
                return id;
            }
            return 0;
        }
        // Water uses the same three image slots as terrain, but its noise and
        // normal textures contain data, not sRGB color. Keep them separate.
        private int WaterLayer(Material material, string property, bool data,
            bool worldProjection, out Vector4 transform)
        {
            transform = new Vector4(1, 1, 0, 0);
            if (!material.HasProperty(property)) return 0;
            Texture source = material.GetTexture(property);
            if (!(source is Texture2D) || IsPlaceholder(source)) return 0;
            int id = ExportTexture(source, data);
            if (id == 0) return 0;
            Vector2 scale = material.GetTextureScale(property);
            Vector2 offset = material.GetTextureOffset(property);
            // Approximate repeat distance in world units when no scale is authored.
            if (worldProjection && scale == Vector2.one) scale = new Vector2(.08f, .08f);
            transform = new Vector4(scale.x, scale.y, offset.x, offset.y);
            return id;
        }
        public void Add(Renderer renderer, int submesh, int slot, int first, int count)
        {
            try { AddMaterial(renderer, submesh, slot, first, count); }
            catch (Exception e) { log.LogWarning("Material " + renderer.name + ": " + e.Message); }
        }
        private void AddMaterial(Renderer renderer, int submesh, int slot, int first, int count)
        {
            Material[] materials = renderer.sharedMaterials;
            Material material = slot >= 0 && slot < materials.Length ? materials[slot] : null;
            int texture = 0, green = 0, blue = 0;
            Vector4 greenUV = new Vector4(1,1,0,0), blueUV = greenUV;
            Vector2 scale = Vector2.one, offset = Vector2.zero;
            Color tint = Color.white;
            float cutoff = -1f;
            string shader = "", property = "", materialName = "", inventory = "";
            if (material == null) tint = SceneExporter.MaterialColor(null);
            else
            {
                shader = material.shader == null ? "" : material.shader.name;
                tint = material.HasProperty("_Color") ? SceneExporter.MaterialColor(material) : Color.white;
                materialName = material.name;
                List<Candidate> candidates = FindCandidates(material, out inventory);
                foreach (Candidate candidate in candidates)
                {
                    int exported = ExportTexture(candidate.Texture);
                    if (exported == 0) continue;
                    texture = exported;
                    property = candidate.Property;
                    scale = material.GetTextureScale(property);
                    offset = material.GetTextureOffset(property);
                    break;
                }
                if (IsTerrain(material))
                {
                    bool triplanar = shader.StartsWith("GKHD/VertexColorBlendTriplanar", StringComparison.Ordinal);
                    Vector4 redUV;
                    string redProperty, greenProperty, blueProperty;
                    int red = TerrainLayer(material, triplanar, new[] { "_T_Diffuse_VR", "_T_DiffuseVR" }, out redUV, out redProperty);
                    green = TerrainLayer(material, triplanar, new[] { "_T_DiffuseVG", "_T_Diffuse_VG" }, out greenUV, out greenProperty);
                    blue = TerrainLayer(material, triplanar, new[] { "_T_DiffuseVB", "_T_Diffuse_VB" }, out blueUV, out blueProperty);
                    if (red != 0 && green != 0 && blue != 0)
                    {
                        texture = red; scale = new Vector2(redUV.x, redUV.y);
                        offset = new Vector2(redUV.z, redUV.w);
                        property = redProperty + "+" + greenProperty + "+" + blueProperty;
                        // -3: world-space projection, -5: mesh UV projection.
                        cutoff = triplanar ? -3f : -5f;
                    }
                    else { texture = green = blue = 0; property = ""; log.LogWarning("Incomplete terrain layers: " + material.name); }
                }
                if (shader == "GKHD/SH_Water")
                {
                    Vector4 foamUV;
                    texture = WaterLayer(material, "_T_Foam", false, true, out foamUV);
                    green = WaterLayer(material, "_T_Noise", true, true, out greenUV);
                    blue = WaterLayer(material, "_T_WaterNormal", true, true, out blueUV);
                    if (texture != 0 && green != 0 && blue != 0)
                    {
                        scale = new Vector2(foamUV.x, foamUV.y);
                        offset = new Vector2(foamUV.z, foamUV.w);
                        property = "_T_Foam+_T_Noise+_T_WaterNormal";
                        cutoff = -6f;
                    }
                    else
                    {
                        texture = green = blue = 0;
                        property = "";
                        tint = new Color(.05f, .35f, .42f, 1f);
                        log.LogWarning("Incomplete water layers: " + material.name);
                    }
                }
                else if (shader == "GKHD/FX/SH_WaterFall")
                {
                    Vector4 flowUV;
                    texture = WaterLayer(material, "_Texture0", true, false, out flowUV);
                    if (texture != 0)
                    {
                        scale = new Vector2(flowUV.x, flowUV.y);
                        offset = new Vector2(flowUV.z, flowUV.w);
                        property = "_Texture0";
                        cutoff = -7f;
                    }
                    else
                    {
                        property = "";
                        tint = new Color(.5f, .75f, .8f, 1f);
                        log.LogWarning("Missing waterfall texture: " + material.name);
                    }
                }
                // Unknown or ambiguous properties remain in the diagnostic inventory.
                // Do not guess which layer represents the final surface color.
                string tag = material.GetTag("RenderType", false, "");
                bool cutout = material.IsKeywordEnabled("_ALPHATEST_ON") || tag == "TransparentCutout" ||
                    shader.IndexOf("cutout", StringComparison.OrdinalIgnoreCase) >= 0 ||
                    shader.IndexOf("foliage", StringComparison.OrdinalIgnoreCase) >= 0 ||
                    shader == "GKHD/Leaves" ||
                    (material.HasProperty("_Mode") && Mathf.RoundToInt(material.GetFloat("_Mode")) == 1);
                // Transparent effects are approximated as cutout for this release, not blended.
                bool transparent = tag == "Transparent" || material.renderQueue >= 3000;
                if (cutoff == -1f && texture != 0 && (cutout || transparent))
                    cutoff = cutout && material.HasProperty("_Cutoff") ? Mathf.Clamp01(material.GetFloat("_Cutoff")) : (cutout ? .5f : .1f);
            }
            if (shader == "GKHD/SH_Sky" && texture != 0) cutoff = -4f;
            // Only diffuse surfaces receive baked lightmaps. Sky and water are shaded independently.
            int lightmap = (cutoff == -4f || cutoff == -6f || cutoff == -7f) ? 0 : CaptureLightmap(renderer);
            Vector4 lightmapST = renderer.lightmapScaleOffset;
            rows.Add(string.Join("\t", new[] { I(renderer.GetInstanceID()), I(submesh), I(first), I(count), I(texture),
                F(scale.x), F(scale.y), F(offset.x), F(offset.y), F(tint.r), F(tint.g), F(tint.b), F(cutoff), Clean(shader), Clean(property), Clean(materialName), Clean(inventory), I(green), I(blue), F(greenUV.x), F(greenUV.y), F(greenUV.z), F(greenUV.w), F(blueUV.x), F(blueUV.y), F(blueUV.z), F(blueUV.w), I(lightmap), F(lightmapST.x), F(lightmapST.y), F(lightmapST.z), F(lightmapST.w) }));
        }

        public void AddDeferred(Renderer renderer, Mesh mesh)
        {
            try { AddDeferredMaterials(renderer, mesh); }
            catch (Exception e) { log.LogWarning("Deferred material " + renderer.name + ": " + e.Message); }
        }
        private void AddDeferredMaterials(Renderer renderer, Mesh mesh)
        {
            MeshRenderer mr = renderer as MeshRenderer;
            int start = mr != null && renderer.isPartOfStaticBatch ? mr.subMeshStartIndex : 0;
            int count = renderer.isPartOfStaticBatch ? renderer.sharedMaterials.Length : mesh.subMeshCount;
            // Some static batches expose a long material array with null slots; only record actual materials.
            Material[] materials = renderer.sharedMaterials;
            for (int slot = 0; slot < count && start + slot < mesh.subMeshCount; ++slot)
                if (slot < materials.Length && materials[slot] != null) Add(renderer, start + slot, slot, -1, 0);
        }
        public void Save()
        {
            rows.Insert(0, "id\tsubmesh\tfirst\tcount\ttexture\tsx\tsy\tox\toy\tr\tg\tb\tcutoff\tshader_b64\tproperty_b64\tmaterial_b64\tinventory_b64\tgreen\tblue\tgsx\tgsy\tgox\tgoy\tbsx\tbsy\tbox\tboy\tlightmap\tlsx\tlsy\tlox\tloy");
            File.WriteAllLines(path + ".materials.tsv", rows.ToArray(), new UTF8Encoding(false));
            log.LogInfo("Materials: " + (rows.Count - 1) + " assignments; " + (nextTexture - 1) + " textures.");
        }
    }
}
