using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Reflection.Emit;
using BepInEx.Logging;
using HarmonyLib;
using UnityEngine;

namespace AlDente
{
    // Update before game scripts. LateUpdate on Plugin is deliberately late
    // for camera capture, so the two jobs must use separate behaviours.
    [DefaultExecutionOrder(-10000)]
    public sealed class InputPump : MonoBehaviour
    {
        internal Func<string> PathProvider;
        private void Update() { ForwardedInput.Poll(PathProvider == null ? null : PathProvider()); }
        private void OnDestroy() { ForwardedInput.Poll(null); }
    }

    // Replace managed call sites, not Unity's native Input internal calls.
    // When the renderer is not focused, every wrapper falls back to Unity.
    public static class ForwardedInput
    {
        private static readonly HashSet<int> held = new HashSet<int>();
        private static readonly HashSet<int> down = new HashSet<int>();
        private static readonly HashSet<int> up = new HashSet<int>();
        private static readonly Dictionary<string, int[]> buttons = new Dictionary<string, int[]>(StringComparer.OrdinalIgnoreCase);
        private static readonly Dictionary<MethodInfo, MethodInfo> replacements = new Dictionary<MethodInfo, MethodInfo>();
        private static readonly Dictionary<short, OpCode> opcodes = new Dictionary<short, OpCode>();
        private static bool focused;
        private static Vector3 mouse;
        private static Vector3 mouseDelta;
        private static Harmony harmony;
        private static ManualLogSource logger;
        private static readonly HashSet<string> unknownBindings = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        public static bool Enabled { get; private set; }
        private static int installedHooks;
        // A valid input file does not prove that the game is reading it.
        // At minimum, require a successful managed call-site installation.
        internal static bool ReadyForTakeover { get { return Enabled && installedHooks > 0; } }

        internal static void Poll(string path)
        {
            var next = new HashSet<int>();
            bool enabled = false, focus = false;
            Vector3 position = mouse;
            try
            {
                if (path != null && File.Exists(path) &&
                    Math.Abs((DateTime.UtcNow - File.GetLastWriteTimeUtc(path)).TotalSeconds) < 0.6 &&
                    new FileInfo(path).Length < 8192)
                {
                    string[] lines = File.ReadAllLines(path);
                    if (lines.Length == 4 && lines[0] == "ADI1" && (lines[1] == "0" || lines[1] == "1"))
                    {
                        string[] xy = lines[2].Split(' ');
                        float x, y;
                        if (xy.Length == 2 && float.TryParse(xy[0], NumberStyles.Float, CultureInfo.InvariantCulture, out x) &&
                            float.TryParse(xy[1], NumberStyles.Float, CultureInfo.InvariantCulture, out y) &&
                            x >= 0 && x <= 1 && y >= 0 && y <= 1)
                        {
                            enabled = true; focus = lines[1] == "1";
                            position = new Vector3(x * Screen.width, y * Screen.height, 0);
                            if (focus) foreach (string token in lines[3].Split(' '))
                            {
                                int key;
                                if (int.TryParse(token, out key) && key > 0 && key <= 329) next.Add(key);
                            }
                        }
                    }
                }
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
            down.Clear(); up.Clear();
            foreach (int key in next) if (!held.Contains(key)) down.Add(key);
            foreach (int key in held) if (!next.Contains(key)) up.Add(key);
            held.Clear(); held.UnionWith(next);
            mouseDelta = focused && focus ? position - mouse : Vector3.zero;
            mouse = position; focused = focus; Enabled = enabled;
        }

        private static int NamedKey(string name)
        {
            if (string.IsNullOrEmpty(name)) return 0;
            if (name.Length == 1) return char.ToLowerInvariant(name[0]);
            string n = name.Replace(" ", "").Replace("-", "");
            if (n.Equals("enter", StringComparison.OrdinalIgnoreCase)) n = "Return";
            if (n.Equals("esc", StringComparison.OrdinalIgnoreCase)) n = "Escape";
            if (n.Equals("up", StringComparison.OrdinalIgnoreCase)) n = "UpArrow";
            if (n.Equals("down", StringComparison.OrdinalIgnoreCase)) n = "DownArrow";
            if (n.Equals("left", StringComparison.OrdinalIgnoreCase)) n = "LeftArrow";
            if (n.Equals("right", StringComparison.OrdinalIgnoreCase)) n = "RightArrow";
            KeyCode code;
            return Enum.TryParse<KeyCode>(n, true, out code) ? (int)code : 0;
        }
        private static bool Bound(string name, HashSet<int> state)
        {
            int[] keys;
            return buttons.TryGetValue(name, out keys) && keys.Any(state.Contains);
        }
        private static bool HasBinding(string name, bool axis)
        {
            bool exists = axis ? (name.Equals("Mouse X", StringComparison.OrdinalIgnoreCase) || name.Equals("Mouse Y", StringComparison.OrdinalIgnoreCase) ||
                buttons.ContainsKey(name + "+") || buttons.ContainsKey(name + "-")) : buttons.ContainsKey(name);
            if (!exists && unknownBindings.Add(name) && logger != null && unknownBindings.Count <= 32)
                logger.LogInfo("Input forwarding: unmapped " + (axis ? "axis " : "button ") + name + "; using original input.");
            return exists;
        }
        private static float Axis(string name)
        {
            if (name.Equals("Mouse X", StringComparison.OrdinalIgnoreCase)) return mouseDelta.x / 10f;
            if (name.Equals("Mouse Y", StringComparison.OrdinalIgnoreCase)) return mouseDelta.y / 10f;
            return (Bound(name + "+", held) ? 1f : 0f) - (Bound(name + "-", held) ? 1f : 0f);
        }

        public static bool GetKey(KeyCode key) { return focused ? held.Contains((int)key) : Input.GetKey(key); }
        public static bool GetKeyDown(KeyCode key) { return focused ? down.Contains((int)key) : Input.GetKeyDown(key); }
        public static bool GetKeyUp(KeyCode key) { return up.Contains((int)key) || (!focused && Input.GetKeyUp(key)); }
        public static bool GetKey(string key) { return focused ? held.Contains(NamedKey(key)) : Input.GetKey(key); }
        public static bool GetKeyDown(string key) { return focused ? down.Contains(NamedKey(key)) : Input.GetKeyDown(key); }
        public static bool GetKeyUp(string key) { return up.Contains(NamedKey(key)) || (!focused && Input.GetKeyUp(key)); }
        public static bool GetMouseButton(int index) { return focused ? held.Contains(323 + index) : Input.GetMouseButton(index); }
        public static bool GetMouseButtonDown(int index) { return focused ? down.Contains(323 + index) : Input.GetMouseButtonDown(index); }
        public static bool GetMouseButtonUp(int index) { return up.Contains(323 + index) || (!focused && Input.GetMouseButtonUp(index)); }
        public static bool get_mousePresent() { return focused || Input.mousePresent; }
        public static bool get_isFocused() { return focused || Application.isFocused; }
        public static Vector3 get_mousePosition() { return focused ? mouse : Input.mousePosition; }
        public static bool get_anyKey() { return focused ? held.Count != 0 : Input.anyKey; }
        public static bool get_anyKeyDown() { return focused ? down.Count != 0 : Input.anyKeyDown; }
        public static float GetAxis(string name) { return focused && HasBinding(name, true) ? Axis(name) : Input.GetAxis(name); }
        public static float GetAxisRaw(string name) { return focused && HasBinding(name, true) ? Axis(name) : Input.GetAxisRaw(name); }
        public static bool GetButton(string name) { return focused && HasBinding(name, false) ? Bound(name, held) : Input.GetButton(name); }
        public static bool GetButtonDown(string name) { return focused && HasBinding(name, false) ? Bound(name, down) : Input.GetButtonDown(name); }
        public static bool GetButtonUp(string name) { return Bound(name, up) || ((!focused || !HasBinding(name, false)) && Input.GetButtonUp(name)); }

        internal static int Install(string bindings, ManualLogSource log)
        {
            if (harmony != null) return 0;
            logger = log;
            foreach (string binding in bindings.Split(';'))
            {
                string[] parts = binding.Split('=');
                if (parts.Length == 2)
                    buttons[parts[0].Trim()] = parts[1].Split(',').Select(k => NamedKey(k.Trim())).Where(k => k != 0).ToArray();
            }
            foreach (MethodInfo method in typeof(Input).GetMethods(BindingFlags.Static | BindingFlags.Public))
            {
                var parameters = method.GetParameters().Select(p => p.ParameterType).ToArray();
                var replacement = typeof(ForwardedInput).GetMethod(method.Name, BindingFlags.Static | BindingFlags.Public, null, parameters, null);
                if (replacement != null && replacement.ReturnType == method.ReturnType && replacement.DeclaringType == typeof(ForwardedInput))
                    replacements[method] = replacement;
            }
            var focus = typeof(Application).GetProperty("isFocused", BindingFlags.Public | BindingFlags.Static);
            if (focus != null && focus.GetGetMethod() != null)
                replacements[focus.GetGetMethod()] = typeof(ForwardedInput).GetMethod("get_isFocused");
            foreach (FieldInfo field in typeof(OpCodes).GetFields(BindingFlags.Public | BindingFlags.Static))
                if (field.FieldType == typeof(OpCode)) { var op = (OpCode)field.GetValue(null); opcodes[op.Value] = op; }
            harmony = new Harmony("aldente.render.input");
            var transpiler = new HarmonyMethod(typeof(ForwardedInput).GetMethod("ReplaceCalls"));
            int patched = 0, failed = 0;
            // Legacy Unity UI uses Input through managed BaseInput methods.
            // Scan game and UI assemblies only; do not touch unrelated plugins.
            // UI assembly can be lazy-loaded by Mono. Load it before scanning.
            try { Assembly.Load("UnityEngine.UI"); } catch (Exception) { }
            foreach (Assembly assembly in AppDomain.CurrentDomain.GetAssemblies())
            {
                string name = assembly.GetName().Name;
                if (name != "Assembly-CSharp" && name != "Assembly-CSharp-firstpass" && name != "UnityEngine.UI") continue;
                Type[] types;
                try { types = assembly.GetTypes(); }
                catch (ReflectionTypeLoadException e) { types = e.Types; }
                foreach (Type type in types)
                {
                    if (type == null || type.ContainsGenericParameters) continue;
                    MethodInfo[] methods;
                    try { methods = type.GetMethods(BindingFlags.DeclaredOnly | BindingFlags.Instance | BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic); }
                    catch (Exception e) { ++failed; if (failed <= 10) log.LogWarning("Input type " + type.Name + ": " + e.Message); continue; }
                    foreach (MethodInfo method in methods)
                    {
                        if (method.IsAbstract || method.ContainsGenericParameters) continue;
                        try
                        {
                            if (!CallsInput(method)) continue;
                            harmony.Patch(method, transpiler: transpiler); ++patched;
                            log.LogDebug("Input hook: " + type.FullName + "." + method.Name);
                        }
                        catch (Exception e)
                        {
                            ++failed;
                            if (failed <= 10) log.LogWarning("Input hook " + type.Name + "." + method.Name + ": " + e.Message);
                        }
                    }
                }
            }
            // Unity UI can ignore input when the original window loses focus.
            // Override only this query, and only while our viewer owns focus.
            try
            {
                var uiAssembly = AppDomain.CurrentDomain.GetAssemblies().FirstOrDefault(a => a.GetName().Name == "UnityEngine.UI");
                var eventSystem = uiAssembly == null ? null : uiAssembly.GetType("UnityEngine.EventSystems.EventSystem");
                var property = eventSystem == null ? null : eventSystem.GetProperty("isFocused", BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic);
                if (property != null && property.GetGetMethod(true) != null)
                    harmony.Patch(property.GetGetMethod(true), prefix: new HarmonyMethod(typeof(ForwardedInput).GetMethod("UiFocusPrefix")));
            }
            catch (Exception e) { log.LogWarning("UI focus hook: " + e.Message); }
            log.LogInfo("Al Dente input: " + patched + " managed call sites patched; " + failed + " errors.");
            installedHooks = patched;
            return patched;
        }
        public static bool UiFocusPrefix(ref bool __result)
        {
            if (!focused) return true;
            __result = true;
            return false;
        }
        public static IEnumerable<CodeInstruction> ReplaceCalls(IEnumerable<CodeInstruction> instructions)
        {
            foreach (var instruction in instructions)
            {
                var method = instruction.operand as MethodInfo;
                MethodInfo replacement;
                if (instruction.opcode == OpCodes.Call && method != null && replacements.TryGetValue(method, out replacement))
                    instruction.operand = replacement;
                yield return instruction;
            }
        }

        // Parse IL only to find candidates. Harmony performs the actual rewrite
        // and preserves labels and exception blocks.
        private static bool CallsInput(MethodInfo method)
        {
            var body = method.GetMethodBody();
            if (body == null) return false;
            byte[] il = body.GetILAsByteArray();
            if (il == null) return false;
            for (int p = 0; p < il.Length;)
            {
                short code = il[p++];
                if (code == 0xfe) { if (p >= il.Length) return false; code = unchecked((short)(0xfe00 | il[p++])); }
                OpCode op;
                if (!opcodes.TryGetValue(code, out op)) return false;
                int size;
                switch (op.OperandType)
                {
                    case OperandType.InlineNone: size = 0; break;
                    case OperandType.ShortInlineBrTarget: case OperandType.ShortInlineI: case OperandType.ShortInlineVar: size = 1; break;
                    case OperandType.InlineVar: size = 2; break;
                    case OperandType.InlineI8: case OperandType.InlineR: size = 8; break;
                    case OperandType.InlineSwitch:
                        if (p + 4 > il.Length) return false;
                        int n = BitConverter.ToInt32(il, p);
                        if (n < 0 || n > (il.Length - p - 4) / 4) return false;
                        size = 4 + 4 * n; break;
                    default: size = 4; break;
                }
                if (size > il.Length - p) return false;
                if (op == OpCodes.Call && size == 4)
                {
                    try
                    {
                        var called = method.Module.ResolveMethod(BitConverter.ToInt32(il, p), method.DeclaringType.GetGenericArguments(), method.GetGenericArguments()) as MethodInfo;
                        if (called != null && replacements.ContainsKey(called)) return true;
                    }
                    catch (ArgumentException) { }
                }
                p += size;
            }
            return false;
        }
        internal static void Stop()
        {
            Poll(null);
            installedHooks = 0;
            if (harmony != null) { harmony.UnpatchSelf(); harmony = null; }
            unknownBindings.Clear(); logger = null;
        }
    }
}
