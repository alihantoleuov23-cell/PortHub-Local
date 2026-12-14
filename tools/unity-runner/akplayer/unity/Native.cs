// Managed stand-ins for the sound engine's native entry points (the game's AkSoundEnginePINVOKE methods).
// The runner's patcher gives each P/Invoke with a same-named, same-signature method here a body that calls it;
// the rest get stubs. Only what the games' Wwise layers reach is implemented: Enter the Gungeon (Wwise 2017) and
// Risk of Rain 2 (Wwise 2022, whose overloads differ: those are marked 2022).
// Callback "pointers" handed back to the game are handles into a table here, read back through the getters below.
using System;
using System.Collections.Generic;
using System.IO;
using UnityEngine;

namespace PortHub.AkPlayer
{
    public static class Native
    {
        const int Success = 1, Fail = 2, FileNotFound = 66;
        const int CbBank = 0x40000000;

        static Engine E;
        static string basePath;
        static readonly Dictionary<string, uint> loaded = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);

        static void Info(string s) { Debug.Log("PortHub audio: " + s); }

        // ---------------- init ----------------

        public static int CSharp_Init(IntPtr a, IntPtr b, IntPtr c, IntPtr d, IntPtr e, IntPtr f, IntPtr g, uint h)
        {
            if (E != null) return Success;
            int rate = AudioSettings.outputSampleRate;
            if (rate <= 0) rate = 48000;
            E = new Engine(rate);
            int logged = 0;
            Engine.Logger = m => { if (DebugLog || logged++ < 50) Info(m); };
            Mixer.Create(E);
            Info("engine started at " + rate + " Hz");
            return Success;
        }
        public static int CSharp_Init(IntPtr settings) { return CSharp_Init(IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, 0); }  // 2022
        // 2022: Wwise's own setup code builds its settings objects natively and fills them in before Init. Each gets a
        // zeroed block (fields read as 0, writes are stubbed), so setup reaches Init instead of a null reference.
        // Getters answer only for a real block: in other games these objects stay null, as before.
        static IntPtr blank;
        static IntPtr Blank() { if (blank == IntPtr.Zero) { blank = System.Runtime.InteropServices.Marshal.AllocHGlobal(4096); for (int i = 0; i < 4096; i += 4) System.Runtime.InteropServices.Marshal.WriteInt32(blank, i, 0); } return blank; }
        static IntPtr Sub(IntPtr p) { return p != IntPtr.Zero ? Blank() : IntPtr.Zero; }
        public static IntPtr CSharp_new_AkInitializationSettings() { return Blank(); }
        public static IntPtr CSharp_AkInitializationSettings_initSettings_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkInitializationSettings_platformSettings_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkInitializationSettings_musicSettings_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkInitializationSettings_streamMgrSettings_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkInitializationSettings_deviceSettings_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkInitializationSettings_unityPlatformSpecificSettings_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkInitSettings_settingsMainOutput_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkInitSettings_szPluginDLLPath_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkOutputSettings_channelConfig_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkDeviceSettings_threadProperties_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkPlatformInitSettings_threadBankManager_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkPlatformInitSettings_threadLEngine_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkPlatformInitSettings_threadMonitor_get(IntPtr p) { return Sub(p); }
        public static IntPtr CSharp_AkPlatformInitSettings_threadOutputMgr_get(IntPtr p) { return Sub(p); }
        public static bool CSharp_IsInitialized() { return E != null; }
        public static void CSharp_Term() { Mixer.Destroy(); E = null; loaded.Clear(); }
        public static int CSharp_RenderAudio__SWIG_0(bool allowSync) { return Success; }
        public static int CSharp_RenderAudio__SWIG_1() { return Success; }
        public static int CSharp_StartOutputCapture(string file) { try { Mixer.StartCapture(file); Info("capturing to " + file); } catch (Exception e) { Info("capture failed: " + e.Message); } return Success; }
        public static int CSharp_StopOutputCapture() { Mixer.StopCapture(); return Success; }
        public static int CSharp_Suspend__SWIG_0(bool render) { Dbg("suspend"); Mixer.Paused = true; return Success; }
        public static int CSharp_Suspend__SWIG_1() { Dbg("suspend"); Mixer.Paused = true; return Success; }
        public static int CSharp_Suspend__SWIG_1(bool render) { Dbg("suspend"); Mixer.Paused = true; return Success; }  // 2022
        public static int CSharp_WakeupFromSuspend__SWIG_1() { Dbg("wakeup"); Mixer.Paused = false; return Success; }  // 2022
        public static uint CSharp_GetIDFromString__SWIG_0(string s) { return Engine.Hash(s); }
        static IntPtr language;
        public static IntPtr CSharp_GetCurrentLanguage() { if (language == IntPtr.Zero) language = System.Runtime.InteropServices.Marshal.StringToHGlobalUni("English(US)"); return language; }  // 2022: read as a UTF-16 string
        public static uint CSharp_GetMajorMinorVersion() { return (2022u << 16) | 1u; }
        public static int CSharp_WakeupFromSuspend() { Dbg("wakeup"); Mixer.Paused = false; return Success; }

        public static int CSharp_SetBasePath(string path) { SetBase(path); return Success; }
        public static int CSharp_AddBasePath(string path) { if (basePath == null) SetBase(path); return Success; }
        static void SetBase(string path)
        {
            basePath = path; CheckDebug(); LoadCodebooks();
            // streamed sounds: <bank folder>/Media/<id>.wem (Wwise 2022 layout), else next to the banks
            if (E != null) try { string m = Path.Combine(path, "Media"); E.Media.StreamFolder = Directory.Exists(m) ? m : path; } catch { }
        }

        // Debug log: a file named "akdebug" in the bank folder logs every event, stop and state the game sends.
        static bool DebugLog;
        static void CheckDebug() { try { DebugLog = File.Exists(Path.Combine(basePath, "akdebug")); if (DebugLog) Info("debug log on"); } catch { } }
        static void Dbg(string m) { if (DebugLog) Info(m); }

        // Vorbis codebooks come from the player's own copy of the game: a cached akcodebooks.bin, else the
        // Linux libAkSoundEngine.so that setup copied next to the banks (they are read out of it once and cached).
        // The cache goes in the game's own data folder: the bank folder may be in shared storage the game can only read.
        static void LoadCodebooks()
        {
            if (E == null || E.Media.Codebooks != null || basePath == null) return;
            try
            {
                string own = null;
                try { own = UnityEngine.Application.persistentDataPath; } catch { }
                string cache = Path.Combine(string.IsNullOrEmpty(own) ? basePath : own, "akcodebooks.bin");
                string lib = Path.Combine(basePath, "libAkSoundEngine.so"), old = Path.Combine(basePath, "akcodebooks.bin");
                if (!File.Exists(lib)) lib = Path.Combine(basePath, "AkSoundEngine.dll");  // a Windows game: its own DLL
                if (!File.Exists(cache) && File.Exists(old)) cache = old;
                if (File.Exists(cache)) { E.Media.Codebooks = ReadBooks(File.ReadAllBytes(cache)); }
                else if (File.Exists(lib))
                {
                    E.Media.Codebooks = Codebooks.Find(File.ReadAllBytes(lib));
                    try { File.WriteAllBytes(cache, WriteBooks(E.Media.Codebooks)); } catch (Exception ex) { Info("could not cache codebooks: " + ex.Message); }
                }
                if (E.Media.Codebooks != null) Info(E.Media.Codebooks.Count + " codebooks loaded");
                else Info("no codebooks found in " + basePath + ": music and Vorbis sounds will be silent");
            }
            catch (Exception ex) { Info("codebooks failed: " + ex.Message); }
        }
        static List<byte[]> ReadBooks(byte[] d)
        {
            var list = new List<byte[]>(); int p = 4, n = BitConverter.ToInt32(d, 0);
            for (int i = 0; i < n; i++) { int len = BitConverter.ToInt32(d, p); p += 4; var b = new byte[len]; Array.Copy(d, p, b, 0, len); p += len; list.Add(b); }
            return list;
        }
        static byte[] WriteBooks(List<byte[]> books)
        {
            var ms = new MemoryStream(); var w = new BinaryWriter(ms);
            w.Write(books.Count); foreach (var b in books) { w.Write(b.Length); w.Write(b); }
            w.Flush(); return ms.ToArray();
        }

        // ---------------- banks ----------------

        static int Load(string name, out uint id)
        {
            id = 0;
            if (E == null) return Fail;
            if (loaded.TryGetValue(name, out id)) return Success;
            string path = basePath != null ? Path.Combine(basePath, name) : name;
            if (!File.Exists(path) && Path.GetExtension(path) == "") path += ".bnk";  // Wwise 2022 asks by bank name
            if (!File.Exists(path)) { Info("bank not found: " + path); return FileNotFound; }
            try
            {
                var b = Bank.Load(path);
                E.LoadBank(b);
                id = b.BankId; loaded[name] = id;
                Info("loaded " + name);
                return Success;
            }
            catch (Exception ex) { Info("bank " + name + " failed: " + ex.Message); return Fail; }
        }
        public static int CSharp_LoadBank__SWIG_0(string name, int pool, out uint id) { return Load(name, out id); }
        public static int CSharp_LoadAndDecodeBank(string name, bool save, out uint id) { return Load(name, out id); }
        public static int CSharp_LoadBank__SWIG_4(string name, IntPtr cb, IntPtr cookie, int pool, out uint id)
        {
            int r = Load(name, out id);
            if (cookie != IntPtr.Zero) lock (pending) pending.Add(new Callback { Type = CbBank, Cookie = (int)cookie, BankId = id, Result = r });
            return r;
        }
        public static int CSharp_LoadBank__SWIG_1(string name, out uint id) { return Load(name, out id); }  // 2022
        // 2022 async loads: the game waits for the bank callback. With no engine, fail at once (the game then
        // completes the load itself) instead of reporting success with a callback that never comes.
        static int LoadAsync(string name, IntPtr cookie, out uint id)
        {
            id = 0;
            if (E == null) return Fail;
            int r = Load(name, out id);
            if (cookie != IntPtr.Zero) lock (pending) pending.Add(new Callback { Type = CbBank, Cookie = (int)cookie, BankId = id, Result = r });
            return r == Success ? Success : r;
        }
        public static int CSharp_LoadBank__SWIG_6(string name, IntPtr cb, IntPtr cookie, out uint id, uint type) { return LoadAsync(name, cookie, out id); }  // 2022
        public static int CSharp_LoadBank__SWIG_7(string name, IntPtr cb, IntPtr cookie, out uint id) { return LoadAsync(name, cookie, out id); }  // 2022
        // 2022: a bank the game read into memory itself
        public static int CSharp_LoadBankMemoryView__SWIG_1(IntPtr mem, uint size, out uint id, out uint type)
        {
            id = 0; type = 0;
            if (E == null || mem == IntPtr.Zero) return Fail;
            try
            {
                var d = new byte[size]; System.Runtime.InteropServices.Marshal.Copy(mem, d, 0, (int)size);
                var b = Bank.Parse(d); E.LoadBank(b); id = b.BankId;
                Info("loaded bank " + id + " from memory");
                return Success;
            }
            catch (Exception ex) { Info("bank from memory failed: " + ex.Message); return Fail; }
        }
        public static int CSharp_UnloadBank__SWIG_5(uint id, IntPtr mem) { return Success; }  // 2022
        public static int CSharp_UnloadBank__SWIG_11(uint id, IntPtr mem, IntPtr cb, IntPtr cookie) { return CSharp_UnloadBank__SWIG_5(id, mem, cb, cookie); }  // 2022
        public static int CSharp_UnloadBank__SWIG_3(uint id, IntPtr mem) { return Success; }
        public static int CSharp_UnloadBank__SWIG_5(uint id, IntPtr mem, IntPtr cb, IntPtr cookie)
        {
            if (cookie != IntPtr.Zero) lock (pending) pending.Add(new Callback { Type = CbBank, Cookie = (int)cookie, BankId = id, Result = Success });
            return Success;
        }
        public static int CSharp_PrepareBank__SWIG_3(int op, uint id) { return Success; }
        public static int CSharp_ClearBanks() { return Success; }
        public static int CSharp_ClearPreparedEvents() { return Success; }

        // ---------------- events ----------------

        static uint Post(uint ev, ulong go, uint flags, IntPtr cb, IntPtr cookie, string name = null)
        {
            if (E == null) return 0;
            bool wantCb = cb != IntPtr.Zero && cookie != IntPtr.Zero;
            uint id = E.PostEvent(ev, go, wantCb ? flags : 0, wantCb ? (int)cookie : 0);
            if (DebugLog) Dbg("post " + (name ?? ev.ToString()) + " go " + go + " -> " + id);
            return id;
        }
        public static uint CSharp_PostEvent__SWIG_0(uint ev, ulong go, uint flags, IntPtr cb, IntPtr cookie, uint nExt, IntPtr ext, uint pid) { return Post(ev, go, flags, cb, cookie); }
        public static uint CSharp_PostEvent__SWIG_1(uint ev, ulong go, uint flags, IntPtr cb, IntPtr cookie, uint nExt, IntPtr ext) { return Post(ev, go, flags, cb, cookie); }
        public static uint CSharp_PostEvent__SWIG_2(uint ev, ulong go, uint flags, IntPtr cb, IntPtr cookie, uint nExt) { return Post(ev, go, flags, cb, cookie); }
        public static uint CSharp_PostEvent__SWIG_3(uint ev, ulong go, uint flags, IntPtr cb, IntPtr cookie) { return Post(ev, go, flags, cb, cookie); }
        public static uint CSharp_PostEvent__SWIG_2(uint ev, ulong go, uint flags, IntPtr cb, IntPtr cookie) { return Post(ev, go, flags, cb, cookie); }  // 2022
        public static uint CSharp_PostEvent__SWIG_3(uint ev, ulong go) { return Post(ev, go, 0, IntPtr.Zero, IntPtr.Zero); }  // 2022
        public static uint CSharp_PostEvent__SWIG_6(string ev, ulong go, uint flags, IntPtr cb, IntPtr cookie) { return Post(Engine.Hash(ev), go, flags, cb, cookie, ev); }  // 2022
        public static uint CSharp_PostEvent__SWIG_7(string ev, ulong go) { return Post(Engine.Hash(ev), go, 0, IntPtr.Zero, IntPtr.Zero, ev); }  // 2022
        public static uint CSharp_PostEvent__SWIG_4(uint ev, ulong go, uint flags) { return Post(ev, go, 0, IntPtr.Zero, IntPtr.Zero); }
        public static uint CSharp_PostEvent__SWIG_5(uint ev, ulong go) { return Post(ev, go, 0, IntPtr.Zero, IntPtr.Zero); }
        public static uint CSharp_PostEvent__SWIG_6(string ev, ulong go, uint flags, IntPtr cb, IntPtr cookie, uint nExt, IntPtr ext, uint pid) { return Post(Engine.Hash(ev), go, flags, cb, cookie, ev); }
        public static uint CSharp_PostEvent__SWIG_7(string ev, ulong go, uint flags, IntPtr cb, IntPtr cookie, uint nExt, IntPtr ext) { return Post(Engine.Hash(ev), go, flags, cb, cookie, ev); }
        public static uint CSharp_PostEvent__SWIG_8(string ev, ulong go, uint flags, IntPtr cb, IntPtr cookie, uint nExt) { return Post(Engine.Hash(ev), go, flags, cb, cookie, ev); }
        public static uint CSharp_PostEvent__SWIG_9(string ev, ulong go, uint flags, IntPtr cb, IntPtr cookie) { return Post(Engine.Hash(ev), go, flags, cb, cookie, ev); }
        public static uint CSharp_PostEvent__SWIG_10(string ev, ulong go, uint flags) { return Post(Engine.Hash(ev), go, 0, IntPtr.Zero, IntPtr.Zero, ev); }
        public static uint CSharp_PostEvent__SWIG_11(string ev, ulong go) { return Post(Engine.Hash(ev), go, 0, IntPtr.Zero, IntPtr.Zero, ev); }

        public static int CSharp_ExecuteActionOnEvent__SWIG_0(uint ev, int action, ulong go, int ms, int curve, uint pid) { if (E != null) E.ExecuteActionOnEvent(ev, action, go, ms); return Success; }
        public static int CSharp_ExecuteActionOnEvent__SWIG_1(uint ev, int action, ulong go, int ms, int curve) { if (E != null) E.ExecuteActionOnEvent(ev, action, go, ms); return Success; }
        public static int CSharp_ExecuteActionOnEvent__SWIG_2(uint ev, int action, ulong go, int ms) { if (E != null) E.ExecuteActionOnEvent(ev, action, go, ms); return Success; }
        public static int CSharp_ExecuteActionOnEvent__SWIG_3(uint ev, int action, ulong go) { if (E != null) E.ExecuteActionOnEvent(ev, action, go, 0); return Success; }
        public static int CSharp_ExecuteActionOnEvent__SWIG_4(uint ev, int action) { if (E != null) E.ExecuteActionOnEvent(ev, action, ulong.MaxValue, 0); return Success; }

        public static void CSharp_StopAll__SWIG_0(ulong go) { Dbg("stopall go " + go); if (E != null) E.StopAll(go); }
        public static void CSharp_StopAll__SWIG_1() { Dbg("stopall"); if (E != null) E.StopAll(ulong.MaxValue); }
        public static void CSharp_StopPlayingID__SWIG_0(uint pid, int ms, int curve) { if (E != null) E.StopPlayingId(pid, ms); }
        public static void CSharp_StopPlayingID__SWIG_1(uint pid, int ms) { if (E != null) E.StopPlayingId(pid, ms); }
        public static void CSharp_StopPlayingID__SWIG_2(uint pid) { if (E != null) E.StopPlayingId(pid, 0); }
        public static int CSharp_PostTrigger__SWIG_0(uint trigger, ulong go) { return Success; }

        // ---------------- game syncs ----------------

        public static int CSharp_SetState__SWIG_0(uint group, uint state) { Dbg("state " + group + "/" + state); if (E != null) E.SetState(group, state); return Success; }
        public static int CSharp_SetState__SWIG_1(string group, string state) { Dbg("state " + group + "/" + state); if (E != null) E.SetState(Engine.Hash(group), Engine.Hash(state)); return Success; }
        public static int CSharp_SetSwitch__SWIG_0(uint group, uint value, ulong go) { if (E != null) E.SetSwitch(group, value, go); return Success; }
        public static int CSharp_SetSwitch__SWIG_1(string group, string value, ulong go) { if (E != null) E.SetSwitch(Engine.Hash(group), Engine.Hash(value), go); return Success; }
        static readonly System.Collections.Generic.Dictionary<uint, float> lastRtpc = new System.Collections.Generic.Dictionary<uint, float>();
        static void Rtpc(uint id, float v, ulong go)
        {
            if (E == null) return;
            E.SetRtpc(id, v, go);
            if (!DebugLog || go != ulong.MaxValue) return;
            float old; lock (lastRtpc) { if (lastRtpc.TryGetValue(id, out old) && Math.Abs(old - v) < 0.5f) return; lastRtpc[id] = v; }
            Dbg("rtpc " + id + " = " + v);
        }
        public static int CSharp_SetRTPCValue__SWIG_0(uint id, float v, ulong go, int ms, int curve, bool bypass) { Rtpc(id, v, go); return Success; }
        public static int CSharp_SetRTPCValue__SWIG_1(uint id, float v, ulong go, int ms, int curve) { Rtpc(id, v, go); return Success; }
        public static int CSharp_SetRTPCValue__SWIG_2(uint id, float v, ulong go, int ms) { Rtpc(id, v, go); return Success; }
        public static int CSharp_SetRTPCValue__SWIG_3(uint id, float v, ulong go) { Rtpc(id, v, go); return Success; }
        public static int CSharp_SetRTPCValue__SWIG_4(uint id, float v) { Rtpc(id, v, ulong.MaxValue); return Success; }
        public static int CSharp_SetRTPCValue__SWIG_8(string id, float v, ulong go) { Rtpc(Engine.Hash(id), v, go); return Success; }
        public static int CSharp_SetRTPCValue__SWIG_9(string id, float v) { Rtpc(Engine.Hash(id), v, ulong.MaxValue); return Success; }
        public static int CSharp_ResetRTPCValue__SWIG_3(uint id, ulong go) { if (E != null) E.ResetRtpc(id, go); return Success; }
        public static int CSharp_ResetRTPCValue__SWIG_4(uint id) { if (E != null) E.ResetRtpc(id, ulong.MaxValue); return Success; }

        // ---------------- game objects and listeners ----------------

        public static int CSharp_RegisterGameObjInternal(ulong go) { return Success; }
        public static int CSharp_RegisterGameObjInternal_WithName(ulong go, string name) { return Success; }
        public static int CSharp_UnregisterGameObjInternal(ulong go) { Dbg("unregister go " + go); if (E != null) E.UnregisterGameObj(go); return Success; }
        public static int CSharp_SetObjectPosition(ulong go, float x, float y, float z, float fx, float fy, float fz, float tx, float ty, float tz)
        { if (E != null) E.SetPosition(go, x, y, z, fx, fy, fz, tx, ty, tz); return Success; }
        public static int CSharp_SetObjectPosition(ulong go, Vector3 p, Vector3 f, Vector3 u)  // 2022
        { if (E != null) E.SetPosition(go, p.x, p.y, p.z, f.x, f.y, f.z, u.x, u.y, u.z); return Success; }
        public static int CSharp_AddListener(ulong emitter, ulong listener) { if (E != null) E.SetListener(listener); return Success; }  // 2022
        public static int CSharp_UnregisterAllGameObj() { return Success; }
        public static int CSharp_AddDefaultListener(ulong go) { if (E != null) E.SetListener(go); return Success; }
        public static int CSharp_RemoveDefaultListener(ulong go) { return Success; }
        public static int CSharp_SetListeners(ulong go, ulong[] listeners, uint n) { return Success; }

        // ---------------- callbacks ----------------
        // Lock() turns queued engine callbacks into a chain of headers; handles are 1-based indexes into `table`.

        sealed class Header { public int Cookie, Type; public int Data, Next; }
        static readonly List<object> table = new List<object>();
        static readonly List<Callback> pending = new List<Callback>();
        static readonly HashSet<int> cancelledCookies = new HashSet<int>();
        static readonly HashSet<uint> cancelledIds = new HashSet<uint>();

        public static int CSharp_AkCallbackSerializer_Init(IntPtr buf, uint size) { return Success; }
        public static int CSharp_AkCallbackSerializer_Init() { return Success; }  // 2022
        public static void CSharp_AkCallbackSerializer_Term() { }
        public static void CSharp_AkCallbackSerializer_SetLocalOutput(uint level) { }
        public static IntPtr CSharp_AkCallbackSerializer_Lock()
        {
            table.Clear();
            var list = new List<Callback>();
            lock (pending) { list.AddRange(pending); pending.Clear(); }
            if (E != null) { Callback c; while (E.TryGetCallback(out c)) list.Add(c); }
            Header prev = null; int first = 0;
            foreach (var c in list)
            {
                if (c.Type != CbBank && (cancelledCookies.Contains(c.Cookie) || cancelledIds.Contains(c.PlayingId))) continue;
                table.Add(c); int data = table.Count;
                var h = new Header { Cookie = c.Cookie, Type = (int)c.Type, Data = data };
                table.Add(h); int hid = table.Count;
                if (prev == null) first = hid; else prev.Next = hid;
                prev = h;
            }
            return (IntPtr)first;
        }
        public static void CSharp_AkCallbackSerializer_Unlock() { table.Clear(); }

        static Header H(IntPtr p) { int i = (int)p; return i > 0 && i <= table.Count ? table[i - 1] as Header : null; }
        static Callback C(IntPtr p) { int i = (int)p; if (i > 0 && i <= table.Count && table[i - 1] is Callback) return (Callback)table[i - 1]; return default(Callback); }

        public static IntPtr CSharp_AkSerializedCallbackHeader_pPackage_get(IntPtr p) { var h = H(p); return h != null ? (IntPtr)h.Cookie : IntPtr.Zero; }
        public static int CSharp_AkSerializedCallbackHeader_eType_get(IntPtr p) { var h = H(p); return h != null ? h.Type : 0; }
        public static IntPtr CSharp_AkSerializedCallbackHeader_GetData(IntPtr p) { var h = H(p); return h != null ? (IntPtr)h.Data : IntPtr.Zero; }
        public static IntPtr CSharp_AkSerializedCallbackHeader_pNext_get(IntPtr p) { var h = H(p); return h != null ? (IntPtr)h.Next : IntPtr.Zero; }

        public static IntPtr CSharp_AkCallbackInfo_pCookie_get(IntPtr p) { return (IntPtr)C(p).Cookie; }
        public static ulong CSharp_AkCallbackInfo_gameObjID_get(IntPtr p) { return C(p).Go; }
        public static uint CSharp_AkEventCallbackInfo_playingID_get(IntPtr p) { return C(p).PlayingId; }
        public static uint CSharp_AkEventCallbackInfo_eventID_get(IntPtr p) { return C(p).EventId; }
        public static uint CSharp_AkMusicSyncCallbackInfo_playingID_get(IntPtr p) { return C(p).PlayingId; }
        public static IntPtr CSharp_AkEventCallbackInfo_SWIGUpcast(IntPtr p) { return p; }
        public static IntPtr CSharp_AkMusicSyncCallbackInfo_SWIGUpcast(IntPtr p) { return p; }
        public static IntPtr CSharp_AkMarkerCallbackInfo_SWIGUpcast(IntPtr p) { return p; }
        public static IntPtr CSharp_AkDurationCallbackInfo_SWIGUpcast(IntPtr p) { return p; }
        public static IntPtr CSharp_AkDynamicSequenceItemCallbackInfo_SWIGUpcast(IntPtr p) { return p; }
        public static IntPtr CSharp_AkMIDIEventCallbackInfo_SWIGUpcast(IntPtr p) { return p; }
        public static IntPtr CSharp_AkMusicPlaylistCallbackInfo_SWIGUpcast(IntPtr p) { return p; }
        public static uint CSharp_AkBankCallbackInfo_bankID_get(IntPtr p) { return C(p).BankId; }
        public static IntPtr CSharp_AkBankCallbackInfo_inMemoryBankPtr_get(IntPtr p) { return IntPtr.Zero; }
        public static int CSharp_AkBankCallbackInfo_loadResult_get(IntPtr p) { return C(p).Result; }
        public static int CSharp_AkBankCallbackInfo_memPoolId_get(IntPtr p) { return 0; }

        public static void CSharp_CancelEventCallbackCookie(IntPtr cookie) { cancelledCookies.Add((int)cookie); }
        public static void CSharp_CancelEventCallback(uint pid) { cancelledIds.Add(pid); if (cancelledIds.Count > 4096) cancelledIds.Clear(); }
        public static void CSharp_CancelBankCallbackCookie(IntPtr cookie) { }
    }
}
