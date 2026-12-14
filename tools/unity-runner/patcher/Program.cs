// Patches a Unity Mono game's managed assemblies so the Linux build runs on Unity's Android player.
// usage: patcher survey <ManagedDir>
//        env: PATCH_STREAMING=<dir> (required for asset bundles), PATCH_PERSISTENT=<dir> (saves), diagnostics PATCH_NO_OCCLUSION, PATCH_NO_STENCIL,
//             PATCH_KEYLOG, PATCH_TRACE[_ALL]; add-ons PATCH_AKPLAYER=<dll>, PATCH_ANDROID_INPUT=<dll>, PATCH_REPLACE=<dll>[,<dll>]
//        patcher patch <SrcManagedDir> <DstManagedDir> <nativeLib1,nativeLib2,...>
//        patcher prepare <GameData> <UnityAndroidSupport> <OutAssets> [<ClassLibs>]
//        patcher prepare-il2cpp <GameData> <UnityAndroidSupport> <OutAssets>   (Windows IL2CPP builds, for the IL2CPP loader)
//        patcher settings <globalgamemanagers> key=value ...   (AudioManager.key / BuildSettings.key for those)
//        patcher libunity <in libunity.so> <out libunity.so>
//        patcher gles3 <shaderxlat> <work dir> <serialized file>...   (OpenGL ES 3 shaders for D3D11-only Unity 5.3, 2020.3, 2021 and 2022 shaders)
//        patcher roundtrip <layouts.json> <serialized file>...   (check: re-writes every object with a layout)
using Mono.Cecil;
using Mono.Cecil.Cil;

var mode = args[0];
switch (mode)
{
    case "prepare": Prep.Prepare(args[1], args[2], args[3], args.Length > 4 ? args[4] : null); return;
    case "prepare-il2cpp": Prep.PrepareIl2cpp(args[1], args[2], args[3]); return;
    case "settings": Prep.Settings(args[1], args.Skip(2)); return;
    case "libunity": Prep.Libunity(args[1], args[2]); return;
    case "gles3": Gles3.Run(args[1], args[2], args.Skip(3)); return;
    case "dumpgles": Gles3.Dump(args[1], args[2], args.Length > 3 ? int.Parse(args[3]) : 6); return;
    case "roundtrip": Prep.Roundtrip(args[1], args.Skip(2)); return;
}
var src = args[1];
var resolver = new TokenResolver();
resolver.AddSearchDirectory(src);
var rp = new ReaderParameters { AssemblyResolver = resolver, ReadingMode = ReadingMode.Immediate };
var skip = new[] { "mscorlib", "System", "Mono.", "UnityEngine", "Boo.", "UnityScript" };

if (mode == "survey")
{
    foreach (var f in Directory.GetFiles(src, "*.dll"))
    {
        var n = Path.GetFileNameWithoutExtension(f);
        AssemblyDefinition a;
        try { a = Tokens.Fix(AssemblyDefinition.ReadAssembly(f, rp)); } catch { continue; }
        var mods = new Dictionary<string, int>();
        var cmd = new List<string>();
        foreach (var t in a.MainModule.GetTypes())
            foreach (var m in t.Methods)
            {
                if (m.IsPInvokeImpl && m.PInvokeInfo != null)
                {
                    var mn = m.PInvokeInfo.Module.Name;
                    mods[mn] = mods.GetValueOrDefault(mn) + 1;
                }
                if (!m.HasBody) continue;
                foreach (var i in m.Body.Instructions)
                    if (i.Operand is MethodReference r && r.DeclaringType.FullName == "System.Environment" &&
                        (r.Name == "get_CommandLine" || r.Name == "GetCommandLineArgs"))
                        cmd.Add($"{t.FullName}.{m.Name} -> {r.Name}");
            }
        if (mods.Count == 0 && cmd.Count == 0) continue;
        Console.WriteLine($"== {n}");
        foreach (var kv in mods) Console.WriteLine($"  pinvoke {kv.Key}: {kv.Value}");
        foreach (var c in cmd) Console.WriteLine($"  cmdline {c}");
    }
    return;
}

if (mode == "patch")
{
    var dst = args[2];
    var libs = new HashSet<string>(args[3].Split(','), StringComparer.OrdinalIgnoreCase);
    // What the game sees as its command line: the desktop executable's name (EtG.x86_64, Stacklands.exe...).
    var gameDir = Path.GetDirectoryName(Path.GetFullPath(src).TrimEnd('/', Path.DirectorySeparatorChar))!;
    var exeName = Path.GetFileName(gameDir).Replace("_Data", "");
    exeName += Directory.Exists(Path.Combine(gameDir, "Plugins", "x86_64")) && Directory.GetFiles(Path.Combine(gameDir, "Plugins", "x86_64"), "*.dll").Length == 0 ? ".x86_64" : ".exe";
    exeName = Environment.GetEnvironmentVariable("PATCH_EXE") ?? exeName;
    // Real Wwise: PATCH_WWISE_EXPORTS=<file> lists the exports of an Android libAkSoundEngine.so (one per line).
    // AkSoundEngine calls stay native; only entry points missing from that library are stubbed.
    var wwiseFile = Environment.GetEnvironmentVariable("PATCH_WWISE_EXPORTS");
    var wwiseExports = wwiseFile != null ? new HashSet<string>(File.ReadAllLines(wwiseFile).Select(l => l.Trim()).Where(l => l.Length > 0)) : null;
    if (wwiseExports != null) libs.Remove("AkSoundEngine");
    // PortHub's own sound player: PATCH_AKPLAYER=<PortHub.AkPlayer.dll>. Each AkSoundEngine P/Invoke with a same-named,
    // same-signature method in PortHub.AkPlayer.Native calls it; the rest become stubs that report success.
    var akFile = Environment.GetEnvironmentVariable("PATCH_AKPLAYER");
    TypeDefinition? akNative = null;
    if (akFile != null)
    {
        resolver.AddSearchDirectory(Path.GetDirectoryName(Path.GetFullPath(akFile)));
        akNative = Tokens.Fix(AssemblyDefinition.ReadAssembly(akFile, rp)).MainModule.GetType("PortHub.AkPlayer.Native");
        if (akNative == null) throw new Exception("PortHub.AkPlayer.Native not found in " + akFile);
        libs.Remove("AkSoundEngine");
    }
    int akRouted = 0, akStubbed = 0, persistentFixed = 0;
    var missingWwise = new SortedSet<string>();
    Directory.CreateDirectory(dst);
    if (akFile != null) File.Copy(akFile, Path.Combine(dst, "PortHub.AkPlayer.dll"), true);
    // Android controllers for Input System games: PATCH_ANDROID_INPUT=<PortHub.AndroidInput.dll>. The Input System calls
    // PortHub.AndroidInput.AndroidGamepad.Register() once its own plugins are set up.
    var inputFile = Environment.GetEnvironmentVariable("PATCH_ANDROID_INPUT");
    MethodDefinition? inputRegister = null;
    if (inputFile != null)
    {
        inputRegister = AssemblyDefinition.ReadAssembly(inputFile, rp).MainModule.GetType("PortHub.AndroidInput.AndroidGamepad")?.Methods.FirstOrDefault(m => m.Name == "Register");
        if (inputRegister == null) throw new Exception("PortHub.AndroidInput.AndroidGamepad.Register not found in " + inputFile);
        File.Copy(inputFile, Path.Combine(dst, "PortHub.AndroidInput.dll"), true);
    }
    // Replacement assemblies: PATCH_REPLACE=<dll>[,<dll>...] are copied over the game's assemblies of the same file
    // name, which are then left alone (Ori and the Blind Forest: PortHub's J2i.Net.XInputWrapper reads the Android
    // controller instead of Windows XInput).
    var replaced = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    foreach (var r in (Environment.GetEnvironmentVariable("PATCH_REPLACE") ?? "").Split(',', StringSplitOptions.RemoveEmptyEntries))
    {
        File.Copy(r, Path.Combine(dst, Path.GetFileName(r)), true);
        replaced.Add(Path.GetFileName(r));
        Console.WriteLine($"{Path.GetFileName(r)}: replaced by PortHub's");
    }
    foreach (var f in Directory.GetFiles(src, "*.dll"))
    {
        var n = Path.GetFileName(f);
        if (skip.Any(s => n.StartsWith(s)) || replaced.Contains(n)) continue;
        AssemblyDefinition a;
        try { a = Tokens.Fix(AssemblyDefinition.ReadAssembly(f, rp)); } catch { continue; }
        var mod = a.MainModule;
        int stubbed = 0, cmdFixed = 0;
        foreach (var t in mod.GetTypes())
            foreach (var m in t.Methods)
            {
                if (wwiseExports != null && m.IsPInvokeImpl && m.PInvokeInfo != null && StripExt(m.PInvokeInfo.Module.Name) == "AkSoundEngine"
                    && !wwiseExports.Contains(m.PInvokeInfo.EntryPoint ?? m.Name))
                {
                    missingWwise.Add(m.PInvokeInfo.EntryPoint ?? m.Name);
                    StubMethod(m, mod);
                    stubbed++;
                    continue;
                }
                if (akNative != null && m.IsPInvokeImpl && m.PInvokeInfo != null && StripExt(m.PInvokeInfo.Module.Name) == "AkSoundEngine")
                {
                    var entry = m.PInvokeInfo.EntryPoint ?? m.Name;
                    var target = akNative.Methods.FirstOrDefault(x => x.Name == entry && x.IsStatic && x.IsPublic &&
                        SameReturn(x.ReturnType.FullName, m.ReturnType.FullName) && x.Parameters.Count == m.Parameters.Count &&
                        x.Parameters.Select(q => q.ParameterType.FullName).SequenceEqual(m.Parameters.Select(q => q.ParameterType.FullName)));
                    if (target != null) { RouteMethod(m, mod.ImportReference(target)); akRouted++; }
                    else
                    {
                        // AKRESULT comes back as Int32: report Success, except for field getters and sizes
                        bool result = m.ReturnType.FullName == "System.Int32" && !entry.EndsWith("_get") && !entry.Contains("GetSizeOf") && !entry.EndsWith("_Get");
                        StubMethod(m, mod, result ? 1 : (int?)null); akStubbed++;
                    }
                    stubbed++;
                    continue;
                }
                if (m.IsPInvokeImpl && m.PInvokeInfo != null && libs.Contains(StripExt(m.PInvokeInfo.Module.Name)))
                {
                    StubMethod(m, mod);
                    stubbed++;
                    continue;
                }
                if (!m.HasBody) continue;
                var il = m.Body.GetILProcessor();
                foreach (var i in m.Body.Instructions.ToList())
                {
                    // Asset bundles must be on normal storage: async texture uploads can't read them from inside the APK.
                    var sa = Environment.GetEnvironmentVariable("PATCH_STREAMING");
                    if (sa != null && i.Operand is MethodReference sr && sr.DeclaringType.FullName == "UnityEngine.Application" && sr.Name == "get_streamingAssetsPath")
                    { i.OpCode = OpCodes.Ldstr; i.Operand = sa; cmdFixed++; continue; }
                    // Saves in shared storage (PATCH_PERSISTENT=<dir>): they then outlive the game's app, so it can be
                    // reinstalled or re-signed without losing them, and PortHub can put Steam Cloud saves there.
                    var pd = Environment.GetEnvironmentVariable("PATCH_PERSISTENT");
                    if (pd != null && i.Operand is MethodReference pr && pr.DeclaringType.FullName == "UnityEngine.Application" && pr.Name == "get_persistentDataPath")
                    { i.OpCode = OpCodes.Ldstr; i.Operand = pd; cmdFixed++; persistentFixed++; continue; }
                    // Games that read their data folder as files (PATCH_DATAPATH=<dir>, e.g. Risk of Rain 2 reads
                    // <dataPath>/StreamingAssets/Language through its own file system): on Android dataPath is the APK
                    // file, so point it at the folder in storage that holds StreamingAssets.
                    var dp = Environment.GetEnvironmentVariable("PATCH_DATAPATH");
                    if (dp != null && i.Operand is MethodReference dr && dr.DeclaringType.FullName == "UnityEngine.Application" && dr.Name == "get_dataPath")
                    { i.OpCode = OpCodes.Ldstr; i.Operand = dp; cmdFixed++; continue; }
                    // The working directory is "/" on Android (read-only); on the desktop it's the game's folder.
                    // Risk of Rain 2's mod loader creates <cwd>/Mods.
                    if (dp != null && i.Operand is MethodReference cr && cr.DeclaringType.FullName == "System.Environment" && cr.Name == "get_CurrentDirectory")
                    { i.OpCode = OpCodes.Ldstr; i.Operand = dp; cmdFixed++; continue; }
                    if (i.Operand is not MethodReference r || r.DeclaringType.FullName != "System.Environment") continue;
                    if (r.Name == "get_CommandLine") { i.OpCode = OpCodes.Ldstr; i.Operand = exeName; cmdFixed++; }
                    else if (r.Name == "GetCommandLineArgs")
                    {
                        // new string[] { exeName }
                        var strT = mod.TypeSystem.String;
                        i.OpCode = OpCodes.Ldc_I4_1; i.Operand = null;
                        var a1 = il.Create(OpCodes.Newarr, strT);
                        var a2 = il.Create(OpCodes.Dup);
                        var a3 = il.Create(OpCodes.Ldc_I4_0);
                        var a4 = il.Create(OpCodes.Ldstr, exeName);
                        var a5 = il.Create(OpCodes.Stelem_Ref);
                        il.InsertAfter(i, a5); il.InsertAfter(i, a4); il.InsertAfter(i, a3); il.InsertAfter(i, a2); il.InsertAfter(i, a1);
                        cmdFixed++;
                    }
                }
            }
        // Android Wwise: SetBasePath only feeds the APK-asset and OBB locations, so banks on storage are never found.
        // Also register the same folder with AddBasePath (a plain-file location): `dup; call AddBasePath; pop` before it.
        var akInit = mod.GetType("AkSoundEngineController")?.Methods.FirstOrDefault(m => m.Name == "Init" && m.HasBody);
        if (wwiseExports != null && akInit != null)
        {
            var ins = akInit.Body.Instructions;
            var addRef = ins.Select(x => x.Operand as MethodReference).FirstOrDefault(r => r != null && r.DeclaringType.Name == "AkSoundEngine" && r.Name == "AddBasePath");
            var il = akInit.Body.GetILProcessor();
            foreach (var x in ins.ToList())
                if (addRef != null && x.Operand is MethodReference r && r.DeclaringType.Name == "AkSoundEngine" && r.Name == "SetBasePath" && r.Parameters.Count == 1)
                {
                    il.InsertBefore(x, il.Create(OpCodes.Dup));
                    il.InsertBefore(x, il.Create(OpCodes.Call, addRef));
                    il.InsertBefore(x, il.Create(OpCodes.Pop));
                    cmdFixed++;
                }
        }
        // Ori and the Blind Forest keeps its saves in %LocalAppData%, or else the current directory ("/" on Android):
        // OutputFolder.get_AppData returns the saves folder (PATCH_PERSISTENT) instead.
        var appData = mod.GetType("OutputFolder")?.Methods.FirstOrDefault(m => m.Name == "get_AppData" && m.HasBody);
        var persistent = Environment.GetEnvironmentVariable("PATCH_PERSISTENT");
        if (appData != null && persistent != null)
        {
            appData.Body.Instructions.Clear(); appData.Body.ExceptionHandlers.Clear();
            var il = appData.Body.GetILProcessor();
            il.Emit(OpCodes.Ldstr, persistent); il.Emit(OpCodes.Ret);
            cmdFixed++;
        }
        // Enter the Gungeon: the foyer loader waits for the Wwise bank callback, which a stub never makes.
        // AttemptSoundEngineInitializationAsync becomes "AUDIO_ENABLED = true; return".
        var gm = mod.GetType("GameManager");
        var asyncInit = gm?.Methods.FirstOrDefault(m => m.Name == "AttemptSoundEngineInitializationAsync");
        var audioFlag = gm?.Fields.FirstOrDefault(f => f.Name == "AUDIO_ENABLED");
        if (asyncInit != null && audioFlag != null && libs.Contains("AkSoundEngine"))
        {
            var il = asyncInit.Body.GetILProcessor();
            var first = asyncInit.Body.Instructions[0];
            il.InsertBefore(first, il.Create(OpCodes.Ldc_I4_1));
            il.InsertBefore(first, il.Create(OpCodes.Stsfld, audioFlag));
            il.InsertBefore(first, il.Create(OpCodes.Ret));
            cmdFixed++;
        }
        // Risk of Rain 2: content loading waits until every Wwise bank load has called back, which a stub never does.
        // SoundbankLoader.doneLoading reports true.
        var rorBanks = mod.GetType("RoR2.WwiseUtils.SoundbankLoader")?.Methods.FirstOrDefault(m => m.Name == "get_doneLoading" && m.HasBody);
        if (rorBanks != null && libs.Contains("AkSoundEngine"))
        {
            var il = rorBanks.Body.GetILProcessor();
            il.InsertBefore(rorBanks.Body.Instructions[0], il.Create(OpCodes.Ret));
            il.InsertBefore(rorBanks.Body.Instructions[0], il.Create(OpCodes.Ldc_I4_1));
            cmdFixed++;
        }
        // Risk of Rain 2 shows "Startup Failure" (quit only) when Steamworks didn't start, which a stubbed steam_api
        // never does. Reads of RoR2Application.steamworksFailed give false; the game carries on without Steam.
        if (libs.Contains("steam_api64") && mod.GetType("RoR2.RoR2Application") is { } ror2App)
            foreach (var t in mod.GetTypes())
                foreach (var m in t.Methods.Where(m => m.HasBody))
                    foreach (var x in m.Body.Instructions.ToList())
                        if (x.OpCode == OpCodes.Ldfld && x.Operand is FieldReference fr && fr.Name == "steamworksFailed" && fr.DeclaringType.FullName == "RoR2.RoR2Application")
                        {
                            x.OpCode = OpCodes.Pop; x.Operand = null;
                            m.Body.GetILProcessor().InsertAfter(x, Instruction.Create(OpCodes.Ldc_I4_0));
                            cmdFixed++;
                        }
        // Risk of Rain 2 runs single-player as a host its own client connects to, and the client's login carries the
        // Steam ID and a Steam auth ticket. With no Steam client they are a fixed ID (1) and an empty ticket.
        var platformAuth = mod.GetType("RoR2.Networking.NetworkManagerSystemSteam")?.Methods.FirstOrDefault(m => m.Name == "PlatformAuth" && m.HasBody);
        if (platformAuth != null && libs.Contains("steam_api64"))
        {
            var il = platformAuth.Body.GetILProcessor();
            foreach (var x in platformAuth.Body.Instructions.ToList())
            {
                if (x.Operand is not MethodReference r || r.DeclaringType.FullName != "Facepunch.Steamworks.Client" || r.Name != "get_Instance") continue;
                var next = x.Next;
                if (next.Operand is MethodReference sidRef && sidRef.Name == "get_SteamId")
                {   // Client.Instance.SteamId -> 1UL
                    x.OpCode = OpCodes.Ldc_I8; x.Operand = 1L;
                    il.Remove(next);
                }
                else if (next.Operand is MethodReference authRef && authRef.Name == "get_Auth" && next.Next.Next.OpCode == OpCodes.Ldfld)
                {   // Client.Instance.Auth.GetAuthSessionTicket().Data -> new byte[0]
                    x.OpCode = OpCodes.Ldc_I4_0; x.Operand = null;
                    var ticket = next.Next; var data = ticket.Next;
                    next.OpCode = OpCodes.Newarr; next.Operand = mod.TypeSystem.Byte;
                    il.Remove(ticket); il.Remove(data);
                }
                cmdFixed++;
            }
        }
        // Addressables: the catalog holds each bundle's CRC, and converted bundles (gles3) no longer match it, so the
        // player refuses them ("CRC Mismatch"). AssetBundleRequestOptions.Crc reports 0, which skips the check.
        var abOptions = mod.GetType("UnityEngine.ResourceManagement.ResourceProviders.AssetBundleRequestOptions")?.Methods.FirstOrDefault(m => m.Name == "get_Crc" && m.HasBody);
        if (abOptions != null)
        {
            var il = abOptions.Body.GetILProcessor();
            il.InsertBefore(abOptions.Body.Instructions[0], il.Create(OpCodes.Ret));
            il.InsertBefore(abOptions.Body.Instructions[0], il.Create(OpCodes.Ldc_I4_0));
            cmdFixed++;
        }
        // Risk of Rain 2: with every Post Processing pass flip-corrected (gles3) the world is still upside down, in
        // every scene. The pass that ends the stack (Uber or FinalPass, through PostProcessLayer.ApplyFlip) flips
        // once more on GL to make up for it: _UVTransform (1, -1, 0, 1) whatever the camera's target.
        var applyFlip = File.Exists(Path.Combine(src, "RoR2.dll")) ? mod.GetType("UnityEngine.Rendering.PostProcessing.PostProcessLayer")?.Methods.FirstOrDefault(m => m.Name == "ApplyFlip" && m.HasBody) : null;
        if (applyFlip != null)
        {
            var ins = applyFlip.Body.Instructions;
            var setv = ins.FirstOrDefault(i => i.OpCode == OpCodes.Ldsfld && i.Operand is FieldReference fr && fr.Name == "UVTransform");
            var consts = setv == null ? new List<Instruction>() : ins.SkipWhile(i => i != setv).Skip(1).Take(4).ToList();
            if (consts.Count == 4 && consts.All(i => i.OpCode == OpCodes.Ldc_R4) && setv!.Previous?.OpCode == OpCodes.Ldarg_2)
            {
                consts[1].Operand = -1f; consts[3].Operand = 1f;
                var il = applyFlip.Body.GetILProcessor();
                il.InsertBefore(ins[0], il.Create(OpCodes.Br, setv.Previous));
                cmdFixed++;
            }
            else Console.WriteLine("  warning: PostProcessLayer.ApplyFlip not as expected, left alone");
        }
        // Risk of Rain 2: Unity's Android player reports the pad's Start as Enter too, and Enter opens the chat box
        // (and with it the on-screen keyboard). There is no chat without Steam: Enter no longer opens it.
        var chatUpdate = mod.GetType("RoR2.UI.ChatBox")?.Methods.FirstOrDefault(m => m.Name == "Update" && m.HasBody);
        if (chatUpdate != null)
        {
            int enterChecks = 0;
            foreach (var x in chatUpdate.Body.Instructions.ToList())
                if (x.OpCode == OpCodes.Call && x.Operand is MethodReference q && q.DeclaringType.FullName == "UnityEngine.Input" && q.Name == "GetKeyDown"
                    && x.Previous != null && (x.Previous.OpCode == OpCodes.Ldc_I4_S && Convert.ToInt32(x.Previous.Operand) == 13 || x.Previous.OpCode == OpCodes.Ldc_I4 && (int)x.Previous.Operand == 271))
                { x.Previous.OpCode = OpCodes.Nop; x.Previous.Operand = null; x.OpCode = OpCodes.Ldc_I4_0; x.Operand = null; enterChecks++; }
            if (enterChecks == 2) cmdFixed++; else Console.WriteLine($"  warning: ChatBox.Update not as expected ({enterChecks} Enter checks)");
        }
        // UImGui (Dear ImGui debug overlay, e.g. Stacklands): with cimgui stubbed its components throw every frame.
        // Their Unity messages (OnEnable, Update...) return at once instead.
        if (libs.Contains("cimgui"))
        {
            var messages = new HashSet<string> { "Awake", "Start", "OnEnable", "OnDisable", "Update", "LateUpdate", "OnDestroy", "OnGUI" };
            foreach (var t in mod.GetTypes().Where(t => t.Namespace == "UImGui" || t.Namespace.StartsWith("UImGui.")))
                foreach (var m in t.Methods.Where(m => m.HasBody && !m.IsStatic && messages.Contains(m.Name) && m.Parameters.Count == 0 && m.ReturnType.FullName == "System.Void"))
                {
                    m.Body.GetILProcessor().InsertBefore(m.Body.Instructions[0], Instruction.Create(OpCodes.Ret));
                    cmdFixed++;
                }
        }
        // Steamworks.NET's SteamManager (e.g. Bomb Rush Cyberfunk) quits the game when SteamAPI_Init fails, which a
        // stubbed steam_api always does. The game carries on without Steam instead.
        var steamMgr = mod.GetType("SteamManager");
        if (steamMgr != null && (libs.Contains("steam_api64") || libs.Contains("steam_api")))
            foreach (var m in steamMgr.Methods.Where(m => m.HasBody))
                foreach (var x in m.Body.Instructions.ToList())
                    if (x.OpCode == OpCodes.Call && x.Operand is MethodReference q && q.Name == "QuitApplication" && q.Parameters.Count == 1)
                    { x.OpCode = OpCodes.Pop; x.Operand = null; cmdFixed++; }
        // Steamworks.NET checks that Steam is initialized before every call and throws otherwise; with steam_api
        // stubbed it never is. The checks return at once, and the stubbed calls give back zeros and nulls.
        var interop = mod.GetType("Steamworks.InteropHelp");
        if (interop != null && (libs.Contains("steam_api64") || libs.Contains("steam_api")))
            foreach (var m in interop.Methods.Where(m => m.Name.StartsWith("TestIfAvailable") && m.HasBody && m.ReturnType.FullName == "System.Void"))
            {
                m.Body.Instructions.Clear(); m.Body.ExceptionHandlers.Clear(); m.Body.Variables.Clear();
                m.Body.GetILProcessor().Emit(OpCodes.Ret);
                cmdFixed++;
            }
        // The callback dispatcher is set up by SteamAPI.Init, which fails: RunFrame throws "Callback dispatcher is not
        // initialized" (Bomb Rush Cyberfunk calls SteamAPI.RunCallbacks while saving on pause). With no Steam there are
        // no callbacks to run.
        var dispatcher = mod.GetType("Steamworks.CallbackDispatcher")?.Methods.FirstOrDefault(m => m.Name == "RunFrame" && m.HasBody && m.ReturnType.FullName == "System.Void");
        if (dispatcher != null && (libs.Contains("steam_api64") || libs.Contains("steam_api")))
        {
            dispatcher.Body.Instructions.Clear(); dispatcher.Body.ExceptionHandlers.Clear(); dispatcher.Body.Variables.Clear();
            dispatcher.Body.GetILProcessor().Emit(OpCodes.Ret);
            cmdFixed++;
        }
        // Bomb Rush Cyberfunk keeps its saves in Steam Cloud (SteamRemoteStorage), which is stubbed: every save and
        // load goes to its local copy instead, <persistentDataPath>/SaveData/<file>.
        var fileTx = mod.GetType("Reptile.AFileTransaction")?.Methods.FirstOrDefault(m => m.Name == "get_IsLocal" && m.HasBody);
        if (fileTx != null && libs.Contains("steam_api64"))
        {
            fileTx.Body.Instructions.Clear();
            var fil = fileTx.Body.GetILProcessor();
            fil.Emit(OpCodes.Ldc_I4_1); fil.Emit(OpCodes.Ret);
            cmdFixed++;
        }
        // Bomb Rush Cyberfunk identifies controllers through Steam Input; its plain Rewired handler takes the same
        // arguments and needs no Steam.
        var guidFactory = mod.GetType("Reptile.ControllerGuidHandlerFactory")?.Methods.FirstOrDefault(m => m.Name == "CreateRewiredControllerGuidHandler" && m.HasBody);
        var rewiredGuidCtor = mod.GetType("Reptile.RewiredControllerGuidHandler")?.Methods.FirstOrDefault(m => m.IsConstructor && !m.IsStatic && m.Parameters.Count == 2);
        if (guidFactory != null && rewiredGuidCtor != null && libs.Contains("steam_api64"))
            foreach (var x in guidFactory.Body.Instructions)
                if (x.OpCode == OpCodes.Newobj && x.Operand is MethodReference c && c.DeclaringType.Name == "SteamControllerGuidHandler")
                { x.Operand = rewiredGuidCtor; cmdFixed++; }
        // Rewired's InputManager script is compiled into the game with per-platform #if blocks, so a desktop build
        // tells Rewired it runs on Windows/Linux/macOS. It then never tries its Android controller definitions, and
        // every Android gamepad is an unknown joystick (Bomb Rush Cyberfunk: inverted Y, no triggers, Start or Select).
        // DetectPlatform reports Android (Rewired.Platforms.Platform.Android = 7) instead.
        var rwDetect = mod.GetType("Rewired.InputManager")?.Methods.FirstOrDefault(m => m.Name == "DetectPlatform" && m.HasBody);
        if (rwDetect != null)
            foreach (var x in rwDetect.Body.Instructions)
                if (x.OpCode == OpCodes.Stfld && x.Operand is FieldReference pf && pf.Name == "platform" && pf.FieldType.Name == "Platform"
                    && x.Previous.OpCode.Code is Code.Ldc_I4_1 or Code.Ldc_I4_4 or Code.Ldc_I4_6)
                { x.Previous.OpCode = OpCodes.Ldc_I4_7; cmdFixed++; }
        // MonoMod (used by Harmony, which Stacklands' mod loader creates for every mod) finds the OS by reading
        // /proc/sys/kernel/ostype. Android's SELinux hides that file from apps, so the platform stays Unknown, and the
        // next step's Is(Linux) asks for the platform again: endless recursion, a stack overflow as soon as a mod
        // loads (Samsung S23+). Starting from Linux (137) instead of Unknown gives what a readable file would: Linux,
        // then Android from /data and /system/build.prop.
        var monoModPlatform = mod.GetType("MonoMod.Utils.PlatformHelper")?.Methods.FirstOrDefault(m => m.Name == "DeterminePlatform" && m.HasBody);
        if (monoModPlatform != null)
        {
            var ins0 = monoModPlatform.Body.Instructions;
            if (ins0.Count > 1 && ins0[0].OpCode == OpCodes.Ldc_I4_S && Convert.ToInt32(ins0[0].Operand) == 17
                && ins0[1].OpCode == OpCodes.Stsfld && ins0[1].Operand is FieldReference cf && cf.Name == "_current")
            { ins0[0].OpCode = OpCodes.Ldc_I4; ins0[0].Operand = 137; cmdFixed++; }
            else Console.Error.WriteLine("  warning: MonoMod's PlatformHelper.DeterminePlatform not as expected; left alone");
        }
        var pluginInit = inputRegister == null ? null : mod.GetType("UnityEngine.InputSystem.InputSystem")?.Methods.FirstOrDefault(m => m.Name == "PerformDefaultPluginInitialization" && m.HasBody);
        if (pluginInit != null)
        {
            var pil = pluginInit.Body.GetILProcessor();
            foreach (var x in pluginInit.Body.Instructions.Where(x => x.OpCode == OpCodes.Ret).ToList())
                pil.InsertBefore(x, pil.Create(OpCodes.Call, mod.ImportReference(inputRegister)));
            cmdFixed++;
        }
        else if (inputRegister != null && mod.Assembly.Name.Name == "Unity.InputSystem")
            Console.Error.WriteLine("  warning: InputSystem.PerformDefaultPluginInitialization not found; controllers not added");
        // Diagnostic (PATCH_NO_STENCIL=1): GameOptions.SupportsStencil -> false selects the game's no-stencil player shader.
        var stencil = mod.GetType("GameOptions")?.Methods.FirstOrDefault(m => m.Name == "get_SupportsStencil");
        if (stencil != null && Environment.GetEnvironmentVariable("PATCH_NO_STENCIL") == "1")
        {
            stencil.Body.Instructions.Clear(); stencil.Body.ExceptionHandlers.Clear();
            var sil = stencil.Body.GetILProcessor();
            sil.Emit(OpCodes.Ldc_I4_0); sil.Emit(OpCodes.Ret);
            cmdFixed++;
        }
        // Fog-of-war texture: created as ARGB32, which this player's Vulkan path uploads with the channels shuffled.
        // RGBA32 holds the same Color[] data without any reordering.
        var genOcc = mod.GetType("OcclusionLayer")?.Methods.FirstOrDefault(m => m.Name == "GenerateOcclusionTexture");
        if (genOcc != null)
            foreach (var i in genOcc.Body.Instructions)
                if (i.OpCode == OpCodes.Newobj && i.Operand is MethodReference ctorRef && ctorRef.DeclaringType.Name == "Texture2D" &&
                    i.Previous.OpCode == OpCodes.Ldc_I4_0 && i.Previous.Previous.OpCode == OpCodes.Ldc_I4_5)
                { i.Previous.Previous.OpCode = OpCodes.Ldc_I4_4; cmdFixed++; }
        // Diagnostic (PATCH_NO_OCCLUSION=1): skip the fog-of-war pass entirely.
        var occ = mod.GetType("Pixelator")?.Methods.FirstOrDefault(m => m.Name == "DoOcclusionUpdate");
        if (occ != null && Environment.GetEnvironmentVariable("PATCH_NO_OCCLUSION") == "1")
        {
            var i0 = occ.Body.Instructions[1]; // ldarg.0; ldfld DoOcclusionLayer
            var oil = occ.Body.GetILProcessor();
            oil.InsertBefore(i0, oil.Create(OpCodes.Pop));
            i0.OpCode = OpCodes.Ldc_I4_0; i0.Operand = null;
            cmdFixed++;
        }
        // Gungeon unfaded layer (intro text): the game draws it into a 480x270 texture cleared to pure red, then a compositor
        // shows the layer wherever it is not exactly red. On this player some near-red pixels slip through as a red line under
        // the intro cards. Instead, the layer camera draws straight onto the faded image (no clear) and the compositor is skipped.
        foreach (var m in mod.GetType("Pixelator")?.Methods.Where(m => m.HasBody && m.Name.StartsWith("RenderGame_")) ?? Enumerable.Empty<MethodDefinition>())
        {
            var ins = m.Body.Instructions; var cil = m.Body.GetILProcessor();
            for (int k = 3; k < ins.Count - 1; k++)
            {
                if (!(ins[k].OpCode == OpCodes.Call && ins[k].Operand is MethodReference gt && gt.Name == "GetTemporary" && gt.Parameters.Count == 2 &&
                      ins[k - 1].Operand is MethodReference vp && vp.Name == "get_V_PIXELS" && ins[k - 2].Operand is MethodReference hp && hp.Name == "get_H_PIXELS")) continue;
                var layerVar = ins[k + 1].Operand as VariableDefinition; if (layerVar == null) continue;
                bool IsLayer(Instruction x) => x.OpCode.Code == Code.Ldloc_S || x.OpCode.Code == Code.Ldloc ? x.Operand == layerVar : false;
                bool target = false, clearFl = false, blit = false;
                for (int j = k + 2; j < ins.Count && !blit; j++)
                {
                    var x = ins[j]; var callee = (ins[j].Operand as MethodReference)?.Name;
                    var next = j + 1 < ins.Count ? ins[j + 1].Operand as MethodReference : null;
                    if (!target && IsLayer(x) && next?.Name == "set_targetTexture") { x.OpCode = OpCodes.Ldarg_2; x.Operand = null; target = true; }
                    else if (!clearFl && x.OpCode == OpCodes.Ldc_I4_2 && next?.Name == "set_clearFlags") { x.OpCode = OpCodes.Ldc_I4_3; clearFl = true; }
                    else if (x.OpCode == OpCodes.Call && callee == "Blit" && ((MethodReference)x.Operand).Parameters.Count == 3 && IsLayer(ins[j - 4]))
                    { x.OpCode = OpCodes.Pop; x.Operand = null; cil.InsertAfter(x, cil.Create(OpCodes.Pop)); cil.InsertAfter(x, cil.Create(OpCodes.Pop)); blit = true; }
                }
                if (target && clearFl && blit) cmdFixed++;
                else Console.Error.WriteLine($"  warning: unfaded-layer patch incomplete in {m.Name} ({target},{clearFl},{blit})");
            }
        }
        // Gungeon lighting mask: RenderGBuffer* redraws the whole scene into a sprite mask (no clear), depth-testing against the
        // main scene render's depth buffer. On this Vulkan player that borrowed depth is stale, so bullets come out partly
        // masked (dark crescents) and leave copies at old positions. The mask texture has its own 24-bit depth: use it, cleared.
        foreach (var m in mod.GetType("Pixelator")?.Methods.Where(m => m.HasBody && m.Name.StartsWith("RenderGBuffer")) ?? Enumerable.Empty<MethodDefinition>())
        {
            var ins = m.Body.Instructions; var cil = m.Body.GetILProcessor();
            for (int k = 3; k < ins.Count; k++)
            {
                if (!(ins[k].Operand is MethodReference st && st.Name == "SetTargetBuffers" && ins[k - 1].OpCode == OpCodes.Ldarg_3 &&
                      ins[k - 2].Operand is MethodReference cb && cb.Name == "get_colorBuffer")) continue;
                var tex = ins[k - 3];
                if (!tex.OpCode.Name.StartsWith("ldloc")) { Console.Error.WriteLine($"  warning: lighting-mask patch skipped in {m.Name}"); continue; }
                int c = k - 4; while (c > 0 && c > k - 16 && !(ins[c].OpCode == OpCodes.Ldc_I4_4 && ins[c + 1].Operand is MethodReference sc && sc.Name == "set_clearFlags")) c--;
                if (c <= k - 16 || c <= 0) { Console.Error.WriteLine($"  warning: lighting-mask patch incomplete in {m.Name}"); continue; }
                ins[c].OpCode = OpCodes.Ldc_I4_3;                                  // clear depth only (the colour was just filled black)
                var depthGetter = new MethodReference("get_depthBuffer", cb.ReturnType, cb.DeclaringType) { HasThis = true };
                ins[k - 1].OpCode = tex.OpCode; ins[k - 1].Operand = tex.Operand;   // ldarg.3 -> ldloc tex
                cil.InsertAfter(ins[k - 1], cil.Create(OpCodes.Callvirt, mod.ImportReference(depthGetter)));
                cmdFixed++; k++;
            }
        }
        // Gungeon render textures: Pixelator takes pooled RenderTexture.GetTemporary textures every frame and some passes draw
        // over what is already there. On this Vulkan player a reused texture keeps old frames, which showed up as bullet
        // trails and half-hidden bullets until a pause made the game allocate fresh ones. Every one is now handed out cleared.
        cmdFixed += ClearedTemporaries(mod);
        // Diagnostic (PATCH_CAPTURE=<file>): record the sound engine's final mix from start-up, for comparing two players.
        var capFile = Environment.GetEnvironmentVariable("PATCH_CAPTURE");
        var capInit = mod.GetType("AkSoundEngineController")?.Methods.FirstOrDefault(m => m.Name == "Init" && m.HasBody);
        var startCap = mod.GetType("AkSoundEngine")?.Methods.FirstOrDefault(m => m.Name == "StartOutputCapture");
        if (capFile != null && capInit != null && startCap != null)
        {
            var sbp = capInit.Body.Instructions.FirstOrDefault(i => i.Operand is MethodReference r && r.Name == "SetBasePath");
            if (sbp != null)
            {
                var after = sbp.Next; var cil = capInit.Body.GetILProcessor();
                var log = mod.GetTypes().SelectMany(t => t.Methods).Where(m => m.HasBody).SelectMany(m => m.Body.Instructions)
                    .Select(x => x.Operand as MethodReference).First(r => r != null && r.DeclaringType.FullName == "UnityEngine.Debug" && r.Name == "Log" && r.Parameters.Count == 1);
                cil.InsertAfter(after, cil.Create(OpCodes.Call, log));
                cil.InsertAfter(after, cil.Create(OpCodes.Call, mod.ImportReference(mod.TypeSystem.String.Resolve().Methods.First(m => m.Name == "Concat" && m.Parameters.Count == 2 && m.Parameters[0].ParameterType.FullName == "System.Object"))));
                cil.InsertAfter(after, cil.Create(OpCodes.Box, startCap.ReturnType));
                cil.InsertAfter(after, cil.Create(OpCodes.Call, startCap));
                // Wwise prefixes writes with the main base path (inside the APK here), so point it at the capture's folder first
                int slash = capFile.LastIndexOf('/');
                cil.InsertAfter(after, cil.Create(OpCodes.Ldstr, slash >= 0 ? capFile.Substring(slash + 1) : capFile));
                cil.InsertAfter(after, cil.Create(OpCodes.Ldstr, "PORTHUB output capture: "));
                if (slash >= 0)
                {
                    cil.InsertAfter(after, cil.Create(OpCodes.Pop));
                    cil.InsertAfter(after, cil.Create(OpCodes.Call, (MethodReference)sbp.Operand));
                    cil.InsertAfter(after, cil.Create(OpCodes.Ldstr, capFile.Substring(0, slash + 1)));
                }
                cmdFixed++;
            }
        }
        cmdFixed += Shims(mod);
        if ((libs.Contains("steam_api64") || libs.Contains("steam_api"))) cmdFixed += NullSafeFacepunch(mod);
        // InControl's Android controller layouts label the Xbox Start/View buttons "Menu"/"View"; games bind
        // Start/Back (what XInput reports on Windows). Relabel them so Start pauses and View opens Back actions.
        foreach (var t in mod.GetTypes().Where(t => t.Namespace == "InControl" && t.Name.Contains("Android")))
            foreach (var ctor in t.Methods.Where(m => m.IsConstructor && m.HasBody))
            {
                var ins = ctor.Body.Instructions;
                for (int k = 0; k + 1 < ins.Count; k++)
                    if (ins[k + 1].OpCode == OpCodes.Stfld && ins[k + 1].Operand is FieldReference fr && fr.Name == "Target" &&
                        fr.DeclaringType.Name == "InputControlMapping" && ins[k].OpCode == OpCodes.Ldc_I4_S &&
                        ins[k].Operand is sbyte sv && (sv == 106 || sv == 109))
                    { ins[k].Operand = (sbyte)(sv == 106 ? 101 : 100); cmdFixed++; }
            }
        // Diagnostic: log every Unity key/joystick-button press ("PORTHUB key JoystickButton10").
        var gmUpdate = gm?.Methods.FirstOrDefault(m => m.Name == "Update" && m.Parameters.Count == 0);
        if (gmUpdate != null && Environment.GetEnvironmentVariable("PATCH_KEYLOG") == "1")
        {
            var getKeyDown = mod.GetTypes().SelectMany(t => t.Methods).Where(m => m.HasBody).SelectMany(m => m.Body.Instructions)
                .Select(i => i.Operand as MethodReference).First(r => r != null && r.DeclaringType.FullName == "UnityEngine.Input" && r.Name == "GetKeyDown" && r.Parameters[0].ParameterType.Name == "KeyCode");
            var keyCodeT = getKeyDown.Parameters[0].ParameterType;
            var dbg = mod.GetTypeReferences().First(r => r.FullName == "UnityEngine.Debug").Resolve();
            var log = mod.ImportReference(dbg.Methods.First(x => x.Name == "Log" && x.Parameters.Count == 1));
            var strDef = new TypeReference("System", "String", mod, mod.TypeSystem.CoreLibrary).Resolve();
            var concat = mod.ImportReference(strDef.Methods.First(x => x.Name == "Concat" && x.Parameters.Count == 2 && x.Parameters[0].ParameterType.FullName == "System.Object"));
            var kl = new MethodDefinition("PortHubKeyLog", MethodAttributes.Private | MethodAttributes.Static, mod.TypeSystem.Void);
            gm!.Methods.Add(kl);
            var v = new VariableDefinition(mod.TypeSystem.Int32); kl.Body.Variables.Add(v); kl.Body.InitLocals = true;
            var k = kl.Body.GetILProcessor();
            var cond = k.Create(OpCodes.Ldloc, v); var body = k.Create(OpCodes.Ldloc, v); var next = k.Create(OpCodes.Ldloc, v);
            k.Emit(OpCodes.Ldc_I4_0); k.Emit(OpCodes.Stloc, v); k.Emit(OpCodes.Br, cond);
            k.Append(body); k.Emit(OpCodes.Call, getKeyDown); k.Emit(OpCodes.Brfalse, next);
            k.Emit(OpCodes.Ldstr, "PORTHUB key "); k.Emit(OpCodes.Ldloc, v); k.Emit(OpCodes.Box, keyCodeT); k.Emit(OpCodes.Call, concat); k.Emit(OpCodes.Call, log);
            k.Append(next); k.Emit(OpCodes.Ldc_I4_1); k.Emit(OpCodes.Add); k.Emit(OpCodes.Stloc, v);
            k.Append(cond); k.Emit(OpCodes.Ldc_I4, 510); k.Emit(OpCodes.Blt, body); k.Emit(OpCodes.Ret);
            var gil = gmUpdate.Body.GetILProcessor();
            gil.InsertBefore(gmUpdate.Body.Instructions[0], gil.Create(OpCodes.Call, kl));
            cmdFixed++;
        }
        if (Environment.GetEnvironmentVariable("PATCH_TRACE") == "1" && n == "Assembly-CSharp.dll") Trace(mod);
        if (stubbed == 0 && cmdFixed == 0) continue;
        a.Write(Path.Combine(dst, n));
        Console.WriteLine($"{n}: stubbed {stubbed} native calls, applied {cmdFixed} fixes");
        if (persistentFixed > 0) { Console.WriteLine($"  saves: {persistentFixed} uses of persistentDataPath point to {Environment.GetEnvironmentVariable("PATCH_PERSISTENT")}"); persistentFixed = 0; }
        if (akRouted + akStubbed > 0) { Console.WriteLine($"  sound: {akRouted} calls go to PortHub's player, {akStubbed} stubbed"); akRouted = akStubbed = 0; }
        if (missingWwise.Count > 0) { Console.WriteLine($"  Wwise entry points missing from the Android library ({missingWwise.Count}):"); foreach (var e in missingWwise) Console.WriteLine("    " + e); missingWwise.Clear(); }
    }
}

// Debug aid: logs "TRACE Type::Method #n" on the 1st, 2nd, 4th, 8th... call of Awake/Start/OnEnable/Update and coroutine steps.
static void Trace(ModuleDefinition mod)
{
    var dbg = mod.GetTypeReferences().First(r => r.FullName == "UnityEngine.Debug").Resolve();
    var log = mod.ImportReference(dbg.Methods.First(m => m.Name == "Log" && m.Parameters.Count == 1));
    var concat = mod.ImportReference(new MethodReference("Concat", mod.TypeSystem.String, mod.TypeSystem.String) { HasThis = false, Parameters = { new ParameterDefinition(mod.TypeSystem.Object), new ParameterDefinition(mod.TypeSystem.Object) } });
    var names = new HashSet<string> { "Awake", "Start", "OnEnable", "Update", "MoveNext" };
    int count = 0;
    foreach (var t in mod.GetTypes().ToList())
    {
        if (t.HasGenericParameters || t.IsInterface || (t.DeclaringType?.HasGenericParameters ?? false)) continue;
        var all = Environment.GetEnvironmentVariable("PATCH_TRACE_ALL") == "1";
        foreach (var m in t.Methods.Where(m => m.HasBody && !m.IsConstructor && !m.HasGenericParameters && (all || (names.Contains(m.Name) && !m.IsStatic && m.Parameters.Count == 0))).ToList())
        {
            var f = new FieldDefinition("__trace_" + (count++), FieldAttributes.Static | FieldAttributes.Private, mod.TypeSystem.Int32);
            t.Fields.Add(f);
            var il = m.Body.GetILProcessor();
            var first = m.Body.Instructions[0];
            var label = (t.DeclaringType != null ? t.DeclaringType.Name + "/" : "") + t.Name + "::" + m.Name + " #";
            var v = new VariableDefinition(mod.TypeSystem.Int32);
            m.Body.Variables.Add(v);
            m.Body.InitLocals = true;
            var seq = new List<Instruction> {
                il.Create(OpCodes.Ldsfld, f), il.Create(OpCodes.Ldc_I4_1), il.Create(OpCodes.Add), il.Create(OpCodes.Dup), il.Create(OpCodes.Stsfld, f), il.Create(OpCodes.Stloc, v),
                il.Create(OpCodes.Ldloc, v), il.Create(OpCodes.Ldloc, v), il.Create(OpCodes.Ldc_I4_1), il.Create(OpCodes.Sub), il.Create(OpCodes.And),
                il.Create(OpCodes.Brtrue, first),
                il.Create(OpCodes.Ldstr, "TRACE " + label), il.Create(OpCodes.Ldloc, v), il.Create(OpCodes.Box, mod.TypeSystem.Int32),
                il.Create(OpCodes.Call, concat), il.Create(OpCodes.Call, log),
            };
            foreach (var i in seq) il.InsertBefore(first, i);
        }
    }
    Console.WriteLine($"traced {count} methods");
}

// Redirects calls that behave differently on Android to small helpers added to the assembly:
// - Assembly.GetTypes(): throws ReflectionTypeLoadException there if any type can't load; the helper returns the
//   types that did load (and logs the first loader error), so FullInspector can still deserialize enemy behaviours.
// - Screen.resolutions: empty on Android; the helper returns the current resolution instead.
static int ClearedTemporaries(ModuleDefinition mod)
{
    var pix = mod.GetType("Pixelator"); if (pix == null) return 0;
    var calls = pix.Methods.Where(m => m.HasBody).SelectMany(m => m.Body.Instructions)
        .Where(i => i.OpCode == OpCodes.Call && i.Operand is MethodReference r && r.Name == "GetTemporary" && r.DeclaringType.FullName == "UnityEngine.RenderTexture").ToList();
    if (calls.Count == 0) return 0;
    var rtDef = ((MethodReference)calls[0].Operand).DeclaringType.Resolve();
    var core = rtDef.Module;
    var gl = core.GetType("UnityEngine.GL"); var color = core.GetType("UnityEngine.Color");
    var getActive = mod.ImportReference(rtDef.Methods.First(m => m.Name == "get_active"));
    var setActive = mod.ImportReference(rtDef.Methods.First(m => m.Name == "set_active"));
    var clear = mod.ImportReference(gl.Methods.First(m => m.Name == "Clear" && m.Parameters.Count == 3));
    var clearColor = mod.ImportReference(color.Methods.First(m => m.Name == "get_clear"));
    var host = new TypeDefinition("", "PortHubRender", TypeAttributes.Public | TypeAttributes.Abstract | TypeAttributes.Sealed | TypeAttributes.BeforeFieldInit, mod.TypeSystem.Object);
    mod.Types.Add(host);
    var made = new Dictionary<string, MethodDefinition>();
    foreach (var i in calls)
    {
        var gt = (MethodReference)i.Operand; var key = gt.FullName;
        if (!made.TryGetValue(key, out var m))
        {
            // static RenderTexture GetTemporary(...) { var rt = RenderTexture.GetTemporary(...); var prev = RenderTexture.active;
            //   RenderTexture.active = rt; GL.Clear(true, true, Color.clear); RenderTexture.active = prev; return rt; }
            m = new MethodDefinition("GetTemporary", MethodAttributes.Public | MethodAttributes.Static | MethodAttributes.HideBySig, gt.ReturnType);
            foreach (var p in gt.Parameters) m.Parameters.Add(new ParameterDefinition(p.ParameterType));
            host.Methods.Add(m);
            var rt = new VariableDefinition(gt.ReturnType); var prev = new VariableDefinition(gt.ReturnType);
            m.Body.Variables.Add(rt); m.Body.Variables.Add(prev);
            var il = m.Body.GetILProcessor();
            for (int a = 0; a < gt.Parameters.Count; a++) il.Emit(OpCodes.Ldarg, m.Parameters[a]);
            il.Emit(OpCodes.Call, gt); il.Emit(OpCodes.Stloc, rt);
            il.Emit(OpCodes.Call, getActive); il.Emit(OpCodes.Stloc, prev);
            il.Emit(OpCodes.Ldloc, rt); il.Emit(OpCodes.Call, setActive);
            il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Call, clearColor); il.Emit(OpCodes.Call, clear);
            il.Emit(OpCodes.Ldloc, prev); il.Emit(OpCodes.Call, setActive);
            il.Emit(OpCodes.Ldloc, rt); il.Emit(OpCodes.Ret);
            made[key] = m;
        }
        i.Operand = m;
    }
    return calls.Count;
}

// Facepunch.Steamworks (the old Client API, e.g. Risk of Rain 2): with steam_api stubbed, Client.Instance is null and the
// game calls through it in many places (Client.Instance.App.IsDlcInstalled(...)). Every instance call on a Facepunch
// type goes through a helper that returns the default value (null, 0, false) when the object is null.
static int NullSafeFacepunch(ModuleDefinition mod)
{
    if (mod.Assembly.Name.Name.StartsWith("Facepunch")) return 0;
    var calls = mod.GetTypes().SelectMany(t => t.Methods).Where(m => m.HasBody).SelectMany(m => m.Body.Instructions)
        .Where(i => (i.OpCode == OpCodes.Callvirt || i.OpCode == OpCodes.Call) && i.Operand is MethodReference r && r.HasThis
            && r.DeclaringType.Namespace.StartsWith("Facepunch.Steamworks") && r.DeclaringType is not GenericInstanceType
            && r is not GenericInstanceMethod && r.Name != ".ctor" && r.DeclaringType.Resolve() is { IsValueType: false })
        .ToList();
    if (calls.Count == 0) return 0;
    var host = new TypeDefinition("", "PortHubFacepunch", TypeAttributes.Public | TypeAttributes.Abstract | TypeAttributes.Sealed | TypeAttributes.BeforeFieldInit, mod.TypeSystem.Object);
    mod.Types.Add(host);
    var made = new Dictionary<string, MethodDefinition>();
    foreach (var i in calls)
    {
        var r = (MethodReference)i.Operand;
        var key = (i.OpCode == OpCodes.Call ? "call " : "") + r.FullName;
        if (!made.TryGetValue(key, out var m))
        {
            // static R Name(T self, ...) { if (self == null) return default; return self.Name(...); }
            m = new MethodDefinition(r.Name + "_" + made.Count, MethodAttributes.Public | MethodAttributes.Static | MethodAttributes.HideBySig, r.ReturnType);
            m.Parameters.Add(new ParameterDefinition(r.DeclaringType));
            foreach (var p in r.Parameters) m.Parameters.Add(new ParameterDefinition(p.ParameterType));
            host.Methods.Add(m);
            var il = m.Body.GetILProcessor();
            var go = il.Create(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Brtrue, go);
            if (r.ReturnType.FullName != "System.Void")
            {
                var v = new VariableDefinition(r.ReturnType); m.Body.Variables.Add(v); m.Body.InitLocals = true;
                il.Emit(OpCodes.Ldloc, v);
            }
            il.Emit(OpCodes.Ret);
            il.Append(go);
            for (int a = 0; a < r.Parameters.Count; a++) il.Emit(OpCodes.Ldarg, m.Parameters[a + 1]);
            il.Emit(i.OpCode, r); il.Emit(OpCodes.Ret);
            made[key] = m;
        }
        i.OpCode = OpCodes.Call; i.Operand = m;
    }
    return calls.Count;
}

static int Shims(ModuleDefinition mod)
{
    MethodReference? FindCall(string type, string name) => mod.GetTypes().SelectMany(t => t.Methods).Where(m => m.HasBody)
        .SelectMany(m => m.Body.Instructions).Select(i => i.Operand as MethodReference)
        .FirstOrDefault(r => r != null && r.DeclaringType.FullName == type && r.Name == name);
    var getTypes = FindCall("System.Reflection.Assembly", "GetTypes");
    var getRes = FindCall("UnityEngine.Screen", "get_resolutions");
    var getSetRes = FindCall("UnityEngine.Screen", "SetResolution");
    var getCurRes = FindCall("UnityEngine.Screen", "get_currentResolution");
    if (getTypes == null && getRes == null && getSetRes == null && getCurRes == null) return 0;
    var host = new TypeDefinition("", "PortHubShims", TypeAttributes.Public | TypeAttributes.Abstract | TypeAttributes.Sealed | TypeAttributes.BeforeFieldInit, mod.TypeSystem.Object);
    mod.Types.Add(host);
    TypeDefinition Corlib(string ns, string n) => new TypeReference(ns, n, mod, mod.TypeSystem.CoreLibrary).Resolve();
    var dbg = mod.GetTypeReferences().FirstOrDefault(r => r.FullName == "UnityEngine.Debug")?.Resolve();
    var redirect = new Dictionary<string, MethodDefinition>();
    if (getTypes != null)
    {
        var typeArr = new ArrayType(mod.ImportReference(Corlib("System", "Type")));
        var rtle = Corlib("System.Reflection", "ReflectionTypeLoadException");
        var m = new MethodDefinition("SafeGetTypes", MethodAttributes.Public | MethodAttributes.Static | MethodAttributes.HideBySig, typeArr);
        m.Parameters.Add(new ParameterDefinition(getTypes.DeclaringType));
        host.Methods.Add(m);
        var b = m.Body; b.InitLocals = true;
        var vArr = new VariableDefinition(typeArr); var vE = new VariableDefinition(mod.ImportReference(rtle));
        var vI = new VariableDefinition(mod.TypeSystem.Int32); var vN = new VariableDefinition(mod.TypeSystem.Int32); var vRes = new VariableDefinition(typeArr);
        foreach (var v in new[] { vArr, vE, vI, vN, vRes }) b.Variables.Add(v);
        var il = b.GetILProcessor();
        var end = il.Create(OpCodes.Ldloc, vArr);
        var tryStart = il.Create(OpCodes.Ldarg_0);
        il.Append(tryStart); il.Emit(OpCodes.Callvirt, getTypes); il.Emit(OpCodes.Stloc, vArr); il.Emit(OpCodes.Leave, end);
        var catchStart = il.Create(OpCodes.Stloc, vE); il.Append(catchStart);
        var getLoader = mod.ImportReference(rtle.Methods.First(x => x.Name == "get_LoaderExceptions"));
        var getTypesProp = mod.ImportReference(rtle.Methods.First(x => x.Name == "get_Types"));
        if (dbg != null)
        {
            var log = mod.ImportReference(dbg.Methods.First(x => x.Name == "Log" && x.Parameters.Count == 1));
            var concat = mod.ImportReference(Corlib("System", "String").Methods.First(x => x.Name == "Concat" && x.Parameters.Count == 2 && x.Parameters[0].ParameterType.FullName == "System.Object"));
            var skip = il.Create(OpCodes.Nop);
            il.Emit(OpCodes.Ldloc, vE); il.Emit(OpCodes.Callvirt, getLoader); il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Brfalse, skip);
            il.Emit(OpCodes.Ldstr, "PORTHUB type load skipped: "); il.Emit(OpCodes.Ldloc, vE); il.Emit(OpCodes.Callvirt, getLoader);
            il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Ldelem_Ref); il.Emit(OpCodes.Call, concat); il.Emit(OpCodes.Call, log);
            il.Append(skip);
        }
        // arr = e.Types; count non-null; copy into res
        il.Emit(OpCodes.Ldloc, vE); il.Emit(OpCodes.Callvirt, getTypesProp); il.Emit(OpCodes.Stloc, vArr);
        il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Stloc, vN); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Stloc, vI);
        var c1 = il.Create(OpCodes.Ldloc, vI); var c1body = il.Create(OpCodes.Ldloc, vArr); var c1next = il.Create(OpCodes.Ldloc, vI);
        il.Emit(OpCodes.Br, c1);
        il.Append(c1body); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelem_Ref); il.Emit(OpCodes.Brfalse, c1next);
        il.Emit(OpCodes.Ldloc, vN); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Add); il.Emit(OpCodes.Stloc, vN);
        il.Append(c1next); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Add); il.Emit(OpCodes.Stloc, vI);
        il.Append(c1); il.Emit(OpCodes.Ldloc, vArr); il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Conv_I4); il.Emit(OpCodes.Blt, c1body);
        il.Emit(OpCodes.Ldloc, vN); il.Emit(OpCodes.Newarr, typeArr.ElementType); il.Emit(OpCodes.Stloc, vRes);
        il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Stloc, vN); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Stloc, vI);
        var c2 = il.Create(OpCodes.Ldloc, vI); var c2body = il.Create(OpCodes.Ldloc, vArr); var c2next = il.Create(OpCodes.Ldloc, vI);
        il.Emit(OpCodes.Br, c2);
        il.Append(c2body); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelem_Ref); il.Emit(OpCodes.Brfalse, c2next);
        il.Emit(OpCodes.Ldloc, vRes); il.Emit(OpCodes.Ldloc, vN); il.Emit(OpCodes.Ldloc, vArr); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelem_Ref); il.Emit(OpCodes.Stelem_Ref);
        il.Emit(OpCodes.Ldloc, vN); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Add); il.Emit(OpCodes.Stloc, vN);
        il.Append(c2next); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Add); il.Emit(OpCodes.Stloc, vI);
        il.Append(c2); il.Emit(OpCodes.Ldloc, vArr); il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Conv_I4); il.Emit(OpCodes.Blt, c2body);
        il.Emit(OpCodes.Ldloc, vRes); il.Emit(OpCodes.Stloc, vArr);
        var catchEnd = il.Create(OpCodes.Leave, end); il.Append(catchEnd);
        il.Append(end); il.Emit(OpCodes.Ret);
        b.ExceptionHandlers.Add(new ExceptionHandler(ExceptionHandlerType.Catch)
        { TryStart = tryStart, TryEnd = catchStart, HandlerStart = catchStart, HandlerEnd = end, CatchType = mod.ImportReference(rtle) });
        redirect["System.Reflection.Assembly::GetTypes"] = m;
    }
    if (getRes != null)
    {
        var screen = getRes.DeclaringType.Resolve();
        var cur = mod.ImportReference(screen.Methods.First(x => x.Name == "get_currentResolution"));
        var resT = getRes.ReturnType; // Resolution[]
        var m = new MethodDefinition("Resolutions", MethodAttributes.Public | MethodAttributes.Static | MethodAttributes.HideBySig, resT);
        host.Methods.Add(m);
        var b = m.Body; var v = new VariableDefinition(resT); b.Variables.Add(v);
        var il = b.GetILProcessor(); var ok = il.Create(OpCodes.Nop);
        il.Emit(OpCodes.Call, getRes); il.Emit(OpCodes.Stloc, v);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Brtrue, ok);
        il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Newarr, ((ArrayType)resT).ElementType); il.Emit(OpCodes.Stloc, v);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Call, cur); il.Emit(OpCodes.Stelem_Any, ((ArrayType)resT).ElementType);
        il.Append(ok);
        // Android reports display modes in the panel's natural orientation: handhelds with portrait panels (Retroid
        // Pocket 5: 1080x1920) list only portrait sizes, and a game that applies one gets a portrait surface squeezed
        // into the landscape screen. Turn every entry landscape.
        var elT = ((ArrayType)resT).ElementType;
        var resDef = elT.Resolve();
        var getW = mod.ImportReference(resDef.Methods.First(x => x.Name == "get_width")); var setW = mod.ImportReference(resDef.Methods.First(x => x.Name == "set_width"));
        var getH = mod.ImportReference(resDef.Methods.First(x => x.Name == "get_height")); var setH = mod.ImportReference(resDef.Methods.First(x => x.Name == "set_height"));
        var vI = new VariableDefinition(mod.TypeSystem.Int32); var vT = new VariableDefinition(mod.TypeSystem.Int32);
        b.Variables.Add(vI); b.Variables.Add(vT); b.InitLocals = true;
        var cond = il.Create(OpCodes.Ldloc, vI); var body = il.Create(OpCodes.Ldloc, v); var next = il.Create(OpCodes.Ldloc, vI);
        il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Stloc, vI); il.Emit(OpCodes.Br, cond);
        il.Append(body); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Call, getW);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Call, getH);
        il.Emit(OpCodes.Bge, next);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Call, getW); il.Emit(OpCodes.Stloc, vT);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelema, elT);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Call, getH); il.Emit(OpCodes.Call, setW);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldloc, vI); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Ldloc, vT); il.Emit(OpCodes.Call, setH);
        il.Append(next); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Add); il.Emit(OpCodes.Stloc, vI);
        il.Append(cond); il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Conv_I4); il.Emit(OpCodes.Blt, body);
        // Android offers only the native size. Add 720p and 900p of the same shape (lowest first: games treat the last
        // entry as the highest), so a game's resolution option can trade sharpness for speed.
        var vNew = new VariableDefinition(resT); b.Variables.Add(vNew);
        var done = il.Create(OpCodes.Ldloc, v);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Conv_I4); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Bne_Un, done);
        il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Call, getH); il.Emit(OpCodes.Ldc_I4, 901); il.Emit(OpCodes.Blt, done);
        il.Emit(OpCodes.Ldc_I4_3); il.Emit(OpCodes.Newarr, elT); il.Emit(OpCodes.Stloc, vNew);
        il.Emit(OpCodes.Ldloc, vNew); il.Emit(OpCodes.Ldc_I4_2); il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Ldelem_Any, elT); il.Emit(OpCodes.Stelem_Any, elT);
        foreach (var (k, hh) in new[] { (0, 720), (1, 900) })
        {
            il.Emit(OpCodes.Ldloc, vNew); il.Emit(OpCodes.Ldc_I4, k); il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Ldelem_Any, elT); il.Emit(OpCodes.Stelem_Any, elT);
            il.Emit(OpCodes.Ldloc, vNew); il.Emit(OpCodes.Ldc_I4, k); il.Emit(OpCodes.Ldelema, elT);
            il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Call, getW); il.Emit(OpCodes.Ldc_I4, hh); il.Emit(OpCodes.Mul);
            il.Emit(OpCodes.Ldloc, v); il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Call, getH); il.Emit(OpCodes.Div);
            il.Emit(OpCodes.Ldc_I4, ~1); il.Emit(OpCodes.And); il.Emit(OpCodes.Call, setW);
            il.Emit(OpCodes.Ldloc, vNew); il.Emit(OpCodes.Ldc_I4, k); il.Emit(OpCodes.Ldelema, elT); il.Emit(OpCodes.Ldc_I4, hh); il.Emit(OpCodes.Call, setH);
        }
        il.Emit(OpCodes.Ldloc, vNew); il.Emit(OpCodes.Stloc, v);
        il.Append(done); il.Emit(OpCodes.Ret);
        redirect["UnityEngine.Screen::get_resolutions"] = m;
    }
    // Screen.currentResolution is portrait on the same handhelds (games fall back to it when no resolution is saved).
    if (getCurRes != null)
    {
        var resT = getCurRes.ReturnType; var resDef = resT.Resolve();
        var getW = mod.ImportReference(resDef.Methods.First(x => x.Name == "get_width")); var setW = mod.ImportReference(resDef.Methods.First(x => x.Name == "set_width"));
        var getH = mod.ImportReference(resDef.Methods.First(x => x.Name == "get_height")); var setH = mod.ImportReference(resDef.Methods.First(x => x.Name == "set_height"));
        var m = new MethodDefinition("CurrentResolution", MethodAttributes.Public | MethodAttributes.Static | MethodAttributes.HideBySig, resT);
        host.Methods.Add(m);
        var b = m.Body; b.InitLocals = true; var v = new VariableDefinition(resT); var t = new VariableDefinition(mod.TypeSystem.Int32); b.Variables.Add(v); b.Variables.Add(t);
        var il = b.GetILProcessor(); var done = il.Create(OpCodes.Ldloc, v);
        il.Emit(OpCodes.Call, getCurRes); il.Emit(OpCodes.Stloc, v);
        il.Emit(OpCodes.Ldloca, v); il.Emit(OpCodes.Call, getW); il.Emit(OpCodes.Ldloca, v); il.Emit(OpCodes.Call, getH); il.Emit(OpCodes.Bge, done);
        il.Emit(OpCodes.Ldloca, v); il.Emit(OpCodes.Call, getW); il.Emit(OpCodes.Stloc, t);
        il.Emit(OpCodes.Ldloca, v); il.Emit(OpCodes.Ldloca, v); il.Emit(OpCodes.Call, getH); il.Emit(OpCodes.Call, setW);
        il.Emit(OpCodes.Ldloca, v); il.Emit(OpCodes.Ldloc, t); il.Emit(OpCodes.Call, setH);
        il.Append(done); il.Emit(OpCodes.Ret);
        redirect["UnityEngine.Screen::get_currentResolution"] = m;
    }
    int n = 0;
    // Screen.SetResolution with a portrait size (from that list, or saved in the game's settings): swap it to landscape.
    var setResCalls = mod.GetTypes().SelectMany(t => t.Methods).Where(x => x.HasBody).SelectMany(x => x.Body.Instructions)
        .Select(i => i.Operand as MethodReference).Where(r => r != null && r.DeclaringType.FullName == "UnityEngine.Screen" && r.Name == "SetResolution")
        .GroupBy(r => r!.FullName).Select(g => g.First()!).ToList();
    var setResShims = new Dictionary<string, MethodDefinition>();
    foreach (var orig in setResCalls)
    {
        var m = new MethodDefinition("SetResolution", MethodAttributes.Public | MethodAttributes.Static | MethodAttributes.HideBySig, mod.TypeSystem.Void);
        foreach (var p in orig.Parameters) m.Parameters.Add(new ParameterDefinition(p.ParameterType));
        host.Methods.Add(m);
        var il = m.Body.GetILProcessor();
        var swapped = il.Create(OpCodes.Ldarg_1); var plain = il.Create(OpCodes.Ldarg_0); var rest = il.Create(OpCodes.Nop);
        il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Ldarg_1); il.Emit(OpCodes.Bge, plain);
        il.Append(swapped); il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Br, rest);
        il.Append(plain); il.Emit(OpCodes.Ldarg_1);
        il.Append(rest);
        for (int k = 2; k < orig.Parameters.Count; k++) il.Emit(OpCodes.Ldarg, m.Parameters[k]);
        il.Emit(OpCodes.Call, orig);
        if (dbg != null)
        {
            var fmt = mod.ImportReference(Corlib("System", "String").Methods.First(x => x.Name == "Format" && x.Parameters.Count == 3 && x.Parameters[1].ParameterType.FullName == "System.Object"));
            il.Emit(OpCodes.Ldstr, "PORTHUB Screen.SetResolution {0}x{1}");
            il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Box, mod.TypeSystem.Int32); il.Emit(OpCodes.Ldarg_1); il.Emit(OpCodes.Box, mod.TypeSystem.Int32);
            il.Emit(OpCodes.Call, fmt); il.Emit(OpCodes.Call, mod.ImportReference(dbg.Methods.First(x => x.Name == "Log" && x.Parameters.Count == 1)));
        }
        il.Emit(OpCodes.Ret);
        setResShims[orig.FullName] = m;
    }
    if (setResShims.Count > 0)
        foreach (var t in mod.GetTypes()) if (t != host) foreach (var mm in t.Methods.Where(x => x.HasBody))
            foreach (var i in mm.Body.Instructions)
                if (i.Operand is MethodReference r && setResShims.TryGetValue(r.FullName, out var to)) { i.Operand = to; n++; }
    foreach (var t in mod.GetTypes()) if (t != host) foreach (var mm in t.Methods.Where(x => x.HasBody))
        foreach (var i in mm.Body.Instructions)
            if (i.Operand is MethodReference r && redirect.TryGetValue(r.DeclaringType.FullName + "::" + r.Name, out var to) && r.Parameters.Count == 0)
            { i.OpCode = OpCodes.Call; i.Operand = to; n++; }
    Console.WriteLine($"  shims: redirected {n} calls");
    return n;
}

// Int32 and UInt32 returns are the same bits: Wwise 2022 made some getters unsigned that PortHub's bridge returns as int.
static bool SameReturn(string a, string b) { return a == b || (a == "System.Int32" && b == "System.UInt32") || (a == "System.UInt32" && b == "System.Int32"); }
static string StripExt(string s) { s = s.EndsWith(".dll", StringComparison.OrdinalIgnoreCase) || s.EndsWith(".so", StringComparison.OrdinalIgnoreCase) ? Path.GetFileNameWithoutExtension(s) : s; return s.StartsWith("lib", StringComparison.OrdinalIgnoreCase) ? s[3..] : s; }

// Turns an extern P/Invoke into a managed method that returns a default value
// (AKRESULT methods return AK_Success, so Wwise setup code believes it worked).
static void RouteMethod(MethodDefinition m, MethodReference target)
{
    m.PInvokeInfo = null;
    m.IsPInvokeImpl = false;
    m.IsPreserveSig = false;
    m.ImplAttributes = MethodImplAttributes.IL | MethodImplAttributes.Managed;
    var body = new MethodBody(m);
    m.Body = body;
    var il = body.GetILProcessor();
    foreach (var p in m.Parameters) il.Emit(OpCodes.Ldarg, p);
    il.Emit(OpCodes.Call, target);
    il.Emit(OpCodes.Ret);
}

static void StubMethod(MethodDefinition m, ModuleDefinition mod, int? intResult = null)
{
    m.PInvokeInfo = null;      // Cecil's setter turns PInvokeImpl back on, so clear the flag after
    m.IsPInvokeImpl = false;
    m.IsPreserveSig = false;
    m.ImplAttributes = MethodImplAttributes.IL | MethodImplAttributes.Managed;
    var body = new MethodBody(m) { InitLocals = true };
    m.Body = body;
    var il = body.GetILProcessor();
    var rt = m.ReturnType;
    foreach (var p in m.Parameters)
        if (p.IsOut && p.ParameterType is ByReferenceType br)
        {
            il.Emit(OpCodes.Ldarg, p);
            il.Emit(OpCodes.Initobj, br.ElementType);
        }
    if (rt.FullName == "System.Void") { il.Emit(OpCodes.Ret); return; }
    if (intResult.HasValue) { il.Emit(OpCodes.Ldc_I4, intResult.Value); il.Emit(OpCodes.Ret); return; }
    var resolved = rt.IsValueType ? rt.Resolve() : null;
    if (resolved != null && resolved.IsEnum && resolved.Name == "AKRESULT") { il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Ret); return; }
    var v = new VariableDefinition(rt);
    body.Variables.Add(v);
    il.Emit(OpCodes.Ldloc, v);
    il.Emit(OpCodes.Ret);
}
