using System;
using System.Globalization;
using System.IO;
using System.Text;
using BepInEx.Logging;
using UnityEngine;
using UnityEngine.Rendering;

namespace AlDente
{
    // Capture scene illumination without changing the game's render settings.
    internal static class LightingCapture
    {
        public static void Save(string capture, ManualLogSource log)
        {
            Light sun = RenderSettings.sun;
            if (sun == null || !sun.isActiveAndEnabled || sun.type != LightType.Directional)
            {
                sun = null;
                foreach (Light light in UnityEngine.Object.FindObjectsOfType<Light>())
                    if (light.isActiveAndEnabled && light.type == LightType.Directional &&
                        (sun == null || light.intensity > sun.intensity)) sun = light;
            }
            Vector3 direction = sun == null ? Vector3.up : -sun.transform.forward;
            direction.z = -direction.z;
            Color direct = sun == null ? Color.black : sun.color.linear * Mathf.Max(0, sun.intensity);
            Color sky = RenderSettings.ambientSkyColor.linear;
            Color equator = RenderSettings.ambientEquatorColor.linear;
            Color ground = RenderSettings.ambientGroundColor.linear;
            if (RenderSettings.ambientMode == AmbientMode.Flat)
                sky = equator = ground = RenderSettings.ambientLight.linear;
            else if (RenderSettings.ambientMode == AmbientMode.Skybox)
            {
                // The skybox is represented by its ambient spherical harmonics.
                // Sample three directions for a compact, low-cost approximation.
                var directions = new[] { Vector3.up, Vector3.right, Vector3.down };
                var samples = new Color[3];
                RenderSettings.ambientProbe.Evaluate(directions, samples);
                sky = samples[0]; equator = samples[1]; ground = samples[2];
            }
            // In skybox mode the probe already contains the ambient intensity.
            if (RenderSettings.ambientMode != AmbientMode.Skybox)
            {
                float intensity = Mathf.Max(0, RenderSettings.ambientIntensity);
                sky *= intensity; equator *= intensity; ground *= intensity;
            }
            var values = new[] { direction.x, direction.y, direction.z, 1f,
                direct.r, direct.g, direct.b, 0f, sky.r, sky.g, sky.b, 0f,
                equator.r, equator.g, equator.b, 0f, ground.r, ground.g, ground.b, 0f };
            var strings = Array.ConvertAll(values, v => v.ToString("R", CultureInfo.InvariantCulture));
            File.WriteAllText(capture + ".lighting", "ALDLIGHT1\n" + string.Join(" ", strings) + "\n", new UTF8Encoding(false));
            log.LogInfo("Lighting: " + (LightmapSettings.lightmaps == null ? 0 : LightmapSettings.lightmaps.Length) + " baked atlas slots; " +
                (sun == null ? "no active sun" : sun.name) + "; ambient " + RenderSettings.ambientMode);
        }

        // Read HDR samples without clamping them to an 8-bit render target.
        // Encode linear irradiance into the existing RGBA8 container using a
        // square-root curve (range 0..8). Alpha 128 marks a baked lightmap;
        // the viewer's white fallback has alpha 255 and is never treated as one.
        public static void ExportAtlas(Texture2D source, string file, ManualLogSource log)
        {
            if (source.width < 1 || source.height < 1 || source.width > 8192 || source.height > 8192)
                throw new InvalidDataException("Lightmap dimensions outside capture limits");
            string format = source.format.ToString();
            bool hdr = format == "BC6H" || format == "RGBAHalf" || format == "RGBAFloat" || format == "RGB9e5Float";
            bool linear = QualitySettings.activeColorSpace == ColorSpace.Linear;
            // Desktop Unity 2018 uses either full HDR or RGBM. The runtime's
            // decode vector is preferred when available; the documented desktop
            // RGBM constants are used otherwise.
            Vector4 decode = Shader.GetGlobalVector("unity_Lightmap_HDR");
            if (!(decode.x > 0f && decode.x <= 100f && decode.y > 0f && decode.y <= 8f))
                decode = new Vector4(linear ? 34.49f : 5f, linear ? 2.2f : 1f, 0, 0);
            RenderTexture previous = RenderTexture.active, target = null;
            bool srgb = GL.sRGBWrite;
            Texture2D copy = null;
            try
            {
                target = RenderTexture.GetTemporary(source.width, source.height, 0,
                    RenderTextureFormat.ARGBHalf, RenderTextureReadWrite.Linear);
                GL.sRGBWrite = false;
                Graphics.Blit(source, target);
                RenderTexture.active = target;
                copy = new Texture2D(source.width, source.height, TextureFormat.RGBAHalf, false, true);
                copy.ReadPixels(new Rect(0, 0, source.width, source.height), 0, 0, false);
                // Read the half-float bytes directly. This avoids GetPixels format
                // restrictions on older Unity builds and an enormous Color[] copy.
                byte[] raw = copy.GetRawTextureData();
                int count = checked(source.width * source.height);
                if (raw.Length != checked(count * 8)) throw new InvalidDataException("Invalid RGBAHalf readback length");
                byte[] bytes = new byte[checked(count * 4)];
                for (int p = 0; p < count; ++p)
                {
                    int offset = p * 8;
                    Color c = new Color(Half(raw, offset), Half(raw, offset + 2),
                        Half(raw, offset + 4), Half(raw, offset + 6));
                    if (!hdr)
                    {
                        float multiplier = decode.x * Mathf.Pow(Mathf.Clamp01(c.a), linear ? decode.y : 1f);
                        c.r *= multiplier; c.g *= multiplier; c.b *= multiplier;
                        if (!linear) c = c.linear;
                    }
                    bytes[p * 4] = Encode(c.r);
                    bytes[p * 4 + 1] = Encode(c.g);
                    bytes[p * 4 + 2] = Encode(c.b);
                    bytes[p * 4 + 3] = 128;
                }
                using (var writer = new BinaryWriter(File.Create(file)))
                {
                    writer.Write((uint)source.width); writer.Write((uint)source.height);
                    writer.Write(bytes);
                }
                log.LogInfo("Lightmap: " + source.name + " " + format + " " + (hdr ? "HDR" : "RGBM") +
                    " " + source.width + "x" + source.height);
            }
            finally
            {
                GL.sRGBWrite = srgb; RenderTexture.active = previous;
                if (copy != null) UnityEngine.Object.Destroy(copy);
                if (target != null) RenderTexture.ReleaseTemporary(target);
            }
        }
        private static readonly float[] HalfValues = MakeHalfTable();
        private static float[] MakeHalfTable()
        {
            var values = new float[65536];
            for (int bits = 0; bits < values.Length; ++bits)
            {
                int exponent = (bits >> 10) & 31, fraction = bits & 1023;
                double sign = (bits & 32768) == 0 ? 1 : -1;
                if (exponent == 31) values[bits] = 0; // Ignore non-finite irradiance.
                else if (exponent == 0) values[bits] = (float)(sign * fraction * Math.Pow(2, -24));
                else values[bits] = (float)(sign * (1.0 + fraction / 1024.0) * Math.Pow(2, exponent - 15));
            }
            return values;
        }
        private static float Half(byte[] raw, int offset)
        {
            return HalfValues[raw[offset] | (raw[offset + 1] << 8)];
        }
        private static byte Encode(float value)
        {
            if (float.IsNaN(value) || float.IsInfinity(value)) value = 0;
            return (byte)Mathf.RoundToInt(Mathf.Sqrt(Mathf.Clamp01(value / 8f)) * 255f);
        }
    }
}
