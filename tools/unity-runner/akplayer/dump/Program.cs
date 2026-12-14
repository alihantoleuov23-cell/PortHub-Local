using System.Collections.Generic;
// PC check tool for PortHub.AkPlayer: bank summary and WAV export of embedded media.
// usage: akdump info <bank> | akdump wav <bank> <wemId|all-adpcm> <outDir>
using System;
using System.IO;
using System.Linq;
using PortHub.AkPlayer;

if (args[0] == "play")
{
    // akdump play <out.wav> <seconds> [t:event:Name | t:state:Group/State | t:switch:Group/Value | t:rtpc:Name=v | t:stopall] ...
    // banks from AKBANKS (folder with Init.bnk, SFX.bnk), codebooks from AKLIB
    var folder = Environment.GetEnvironmentVariable("AKBANKS");
    var eng = new Engine(48000);
    Engine.Logger = m => Console.WriteLine("  [engine] " + m);
    eng.Media.Codebooks = Codebooks.Find(File.ReadAllBytes(Environment.GetEnvironmentVariable("AKLIB")));
    foreach (var b in new[] { "Init.bnk", "SFX.bnk" }) eng.LoadBank(Bank.Load(Path.Combine(folder, b)));
    double secs = double.Parse(args[2]);
    var cmds = args.Skip(3).Select(c => { var i = c.IndexOf(':'); return (t: double.Parse(c[..i]), what: c[(i + 1)..]); }).OrderBy(c => c.t).ToList();
    int total = (int)(secs * 48000), blk = 1024, pos = 0, ci = 0;
    var outAll = new float[total * 2]; var buf = new float[blk * 2];
    var sw = System.Diagnostics.Stopwatch.StartNew();
    while (pos < total)
    {
        while (ci < cmds.Count && cmds[ci].t * 48000 <= pos)
        {
            var w = cmds[ci++].what; var parts = w.Split(':', 2);
            Console.WriteLine($"{pos / 48000.0:F2}s {w}");
            switch (parts[0])
            {
                case "event": eng.PostEvent(Engine.Hash(parts[1]), 1, Engine.CbEndOfEvent, 0); break;
                case "state": { var gs = parts[1].Split('/'); eng.SetState(Engine.Hash(gs[0]), Engine.Hash(gs[1])); break; }
                case "switch": { var gs = parts[1].Split('/'); eng.SetSwitch(Engine.Hash(gs[0]), Engine.Hash(gs[1]), 1); break; }
                case "rtpc": { var gs = parts[1].Split('='); eng.SetRtpc(Engine.Hash(gs[0]), float.Parse(gs[1]), 0); break; }
                case "stopall": eng.StopAll(ulong.MaxValue); break;
                case "pos": { var v = parts[1].Split(',').Select(float.Parse).ToArray(); eng.SetPosition(1, v[0], v[1], v[2], 0, 0, 1, 0, 1, 0); break; }
            }
        }
        int n = Math.Min(blk, total - pos);
        eng.Render(buf, n);
        Array.Copy(buf, 0, outAll, pos * 2, n * 2);
        pos += n;
        if (Environment.GetEnvironmentVariable("AKTRACE") != null && pos % (48000 * 5) < blk) Console.WriteLine($"{pos / 48000.0:F1}s {eng.DebugVoices()}");
        while (eng.TryGetCallback(out var cb)) Console.WriteLine($"{pos / 48000.0:F2}s callback {cb.Type:X} playing {cb.PlayingId}");
    }
    double peak = outAll.Max(Math.Abs), rms = Math.Sqrt(outAll.Average(x => (double)x * x));
    Console.WriteLine($"rendered {secs}s in {sw.Elapsed.TotalSeconds:F2}s; peak {peak:F3}, rms {rms:F4}");
    WriteWav(args[1], outAll, 2, 48000);
    return;
}
if (args[0] == "rsbits")
{
    // akdump rsbits <bank> : tally of random/sequence container flag bytes with mode and loop count
    var bk = Bank.Load(args[1]); var tally = new SortedDictionary<string, int>();
    foreach (var o in bk.Objects.Values) { object x; try { x = HircParser.Parse(o); } catch { continue; }
        if (x is RanSeqNode r) { var k = $"bits {r.Bits:X2} mode {r.Mode} loop {(r.LoopCount == 0 ? "inf" : r.LoopCount == 1 ? "1" : ">1")} trans {r.TransitionMode}"; tally[k] = tally.TryGetValue(k, out var c) ? c + 1 : 1; } }
    foreach (var kv in tally) Console.WriteLine($"{kv.Value,6} {kv.Key}");
    return;
}
if (args[0] == "describe")
{
    // akdump describe <bank> <EventName|id> : actions and the node tree under each target
    var bk = Bank.Load(args[1]);
    var all = bk.Objects.Values.Select(o => { try { return (o.Id, obj: HircParser.Parse(o)); } catch { return (o.Id, obj: (object)null); } }).Where(x => x.obj != null).ToDictionary(x => x.Id, x => x.obj);
    uint eid = uint.TryParse(args[2], out var num) ? num : Engine.Hash(args[2]);
    void Tree(uint id, int depth)
    {
        if (depth > 6) return;
        var pad = new string(' ', depth * 2);
        if (!all.TryGetValue(id, out var o)) { Console.WriteLine($"{pad}{id}: (not in this bank)"); return; }
        var n = o as Node;
        string extra = o switch
        {
            MusicSwitchNode ms => $" groups [{string.Join(",", ms.GroupIds)}] types [{string.Join(",", ms.GroupTypes)}] tree {ms.Tree.Length} rules {ms.Rules.Count}",
            MusicSegmentNode sg => $" dur {sg.Duration:F0} entry {sg.EntryCue:F0} exit {sg.ExitCue:F0} tempo {sg.Tempo}",
            MusicTrackNode tr => $" type {tr.TrackType} clips {tr.Clips.Count} sub {tr.NumSubTracks}",
            SwitchNode s => $" group {s.GroupId} type {s.GroupType} default {s.DefaultSwitch}",
            RanSeqNode r => $" mode {r.Mode} cont {r.IsContinuous} bits {r.Bits:X2} loop {r.LoopCount}",
            SoundNode so => $" src {so.SourceId}",
            _ => ""
        };
        string props = n?.Props != null ? string.Join(" ", n.Props.Ids.Select((pid, i) => $"p{pid:X}={n.Props.F(pid, 0):G4}")) : "";
        Console.WriteLine($"{pad}{id}: {o.GetType().Name}{extra} parent {n?.ParentId} bus {n?.BusId} {props} states {n?.States.Count} rtpc {n?.Rtpcs.Count}");
        IEnumerable<uint> kids = o switch { MusicSwitchNode ms => ms.Tree.Where(t => t.ChildCount == 0 || ms.GroupIds.Length == 0).Select(t => t.AudioNode).Distinct(), MusicRanSeqNode rs => rs.Children, Node nn => nn.Children, _ => new uint[0] };
        foreach (var k in kids.Take(8)) Tree(k, depth + 1);
    }
    if (all.TryGetValue(eid, out var eo) && eo is EventObj ev)
        foreach (var aid in ev.Actions)
        {
            var a = all[aid] as ActionObj;
            Console.WriteLine($"action {aid}: type 0x{a.ActionType:X4} target {a.Target} group {a.Group} value {a.Value} props {string.Join(",", a.Props.Ids.Select(x => x.ToString("X")))}");
            if (a.Kind == 4) Tree(a.Target, 1);
        }
    else Tree(eid, 0);
    if (all.TryGetValue(eid, out var tn) && tn is MusicSwitchNode msw)
    {
        for (int i = 0; i < msw.Tree.Length; i++) { var t = msw.Tree[i]; Console.WriteLine($"  tree[{i}] key {t.Key} child {t.ChildIndex}+{t.ChildCount} node {t.AudioNode}"); }
        foreach (var r in msw.Rules) Console.WriteLine($"  rule src [{string.Join(",", r.Src)}] dst [{string.Join(",", r.Dst)}] sync {r.SyncType} out {r.SrcTime}ms@{r.SrcFadeOffset} in {r.DstTime}ms@{r.DstFadeOffset} pre {r.PlayPreEntry} post {r.PlayPostExit} trans {r.HasTransObj}/{r.TransSegment}");
    }
    return;
}
if (args[0] == "ducks")
{
    foreach (var bn in new[] { "Init.bnk", "SFX.bnk" })
        foreach (var o in Bank.Load(Path.Combine(Environment.GetEnvironmentVariable("AKBANKS"), bn)).Objects.Values)
        { object x; try { x = HircParser.Parse(o); } catch { continue; }
          if (x is BusNode b) { Console.WriteLine($"{bn} bus {o.Id} parent {b.ParentId} hdr {b.HdrBits:X2} props {string.Join(" ", b.Props.Ids.Select((p, k) => $"p{p:X}={b.Props.F(p, 0):G4}"))}"); } if (x is BusNode b2) foreach (var d in b2.Ducks) Console.WriteLine($"{bn} bus {o.Id} (parent {b2.ParentId}, max {b2.MaxDuck}, recovery {b2.Recovery}) ducks {d.Bus} by {d.Volume} dB, out {d.FadeOut} in {d.FadeIn} prop {d.Prop}"); }
    return;
}
if (args[0] == "props")
{
    var bk = Bank.Load(args[1]);
    var stats = new SortedDictionary<string, List<uint>>();
    foreach (var o in bk.Objects.Values)
    {
        object x; try { x = HircParser.Parse(o); } catch { continue; }
        if (x is Node n && n.Props != null)
            for (int i = 0; i < n.Props.Ids.Count; i++)
            {
                var key = $"{n.GetType().Name,-16} 0x{n.Props.Ids[i]:X2}";
                if (!stats.ContainsKey(key)) stats[key] = new List<uint>();
                stats[key].Add(n.Props.Values[i]);
            }
    }
    foreach (var kv in stats)
    {
        var f = kv.Value.Select(v => BitConverter.ToSingle(BitConverter.GetBytes(v))).ToList();
        var distinct = kv.Value.Distinct().Take(6).Select(v => { var fl = BitConverter.ToSingle(BitConverter.GetBytes(v)); return Math.Abs(fl) < 1e-30 && v != 0 ? $"int{v}" : $"{fl:G4}"; });
        Console.WriteLine($"{kv.Key}: {kv.Value.Count,5}  e.g. {string.Join(" ", distinct)}");
    }
    return;
}
if (args[0] == "params")
{
    var folder = Environment.GetEnvironmentVariable("AKBANKS");
    var all = new Dictionary<uint, object>();
    foreach (var b in new[] { "Init.bnk", "SFX.bnk" })
        foreach (var o in Bank.Load(Path.Combine(folder, b)).Objects.Values) { try { var x = HircParser.Parse(o); if (x != null) all[o.Id] = x; } catch { } }
    uint id = uint.Parse(args[1]), bus = 0;
    while (id != 0 && all.TryGetValue(id, out var o) && o is Node n)
    {
        Console.WriteLine($"{id} {n.GetType().Name}: vol {n.Props.F(0, 0)} makeup {n.Props.F(6, 0)} busvol {n.Props.F(5, 0)} bus {n.BusId} states [{string.Join("; ", n.States.Select(sg => sg.GroupId + ":" + string.Join(",", sg.States.Zip(sg.StateObjs, (a, c) => a + "=" + (all.TryGetValue(c, out var so) && so is StateObj st ? string.Join("/", st.Props.Select(kv => kv.Key + ":" + kv.Value)) : "?")))))}] rtpc [{string.Join(",", n.Rtpcs.Select(r => r.RtpcId + "->p" + r.ParamId))}]");
        if (bus == 0 && n.BusId != 0) bus = n.BusId;
        id = n is BusNode ? n.ParentId : n.ParentId;
        if (id == 0 && bus != 0) { id = bus; bus = uint.MaxValue; }
    }
    return;
}
if (args[0] == "transobj")
{
    int rules = 0, withObj = 0;
    var tb = Bank.Load(args[1]);
    foreach (var o in tb.Objects.Values)
    {
        MusicTransNode m; try { m = HircParser.Parse(o) as MusicTransNode; } catch { continue; }
        if (m == null) continue;
        foreach (var r in m.Rules) { rules++; if (r.HasTransObj && r.TransSegment != 0) { withObj++; if (withObj <= 10) Console.WriteLine($"{o.Type} {o.Id}: seg {r.TransSegment} src [{string.Join(",", r.Src)}] dst [{string.Join(",", r.Dst)}] in {r.TOFadeInTime} out {r.TOFadeOutTime}"); } }
    }
    Console.WriteLine($"{rules} rules, {withObj} with a transition segment");
    return;
}
if (args[0] == "list3d")
{
    var folder = Environment.GetEnvironmentVariable("AKBANKS");
    var eng = new Engine(48000);
    foreach (var b in new[] { "Init.bnk", "SFX.bnk" }) eng.LoadBank(Bank.Load(Path.Combine(folder, b)));
    eng.Render(new float[2048], 1024);
    var names = System.Text.RegularExpressions.Regex.Matches(File.ReadAllText(Path.Combine(folder, "SoundbanksInfo.xml")), @"<Event Id=""(\d+)"" Name=""([^""]+)""").Select(m => m.Groups[2].Value).ToList();
    int n3 = 0;
    foreach (var name in names)
    {
        var ev = eng.Get<EventObj>(Engine.Hash(name)); if (ev == null) continue;
        foreach (var aid in ev.Actions)
        {
            var a = eng.Get<ActionObj>(aid); if (a == null || a.Kind != 4) continue;
            var sp = eng.SpatialFor(a.Target, eng.Go(99));
            if (sp.Is3D) { n3++; if (n3 <= 15) Console.WriteLine(name); }
        }
    }
    Console.WriteLine($"{n3} play actions are 3D");
    return;
}
if (args[0] == "gcstat")
{
    // akdump gcstat: heap after loading every bank (AKBANKS) and bytes allocated per second of mixing busy events
    var folder = Environment.GetEnvironmentVariable("AKBANKS");
    long m0 = GC.GetTotalMemory(true);
    var eng = new Engine(48000);
    eng.Media.Codebooks = Codebooks.Find(File.ReadAllBytes(Environment.GetEnvironmentVariable("AKLIB")));
    LoadBanks(eng, folder);
    long m1 = GC.GetTotalMemory(true);
    Console.WriteLine($"banks: {(m1 - m0) / 1048576} MB managed after load");
    var names = EventNames(folder).Where(n => n.name.StartsWith("Play_")).ToList();
    var rnd = new Random(1); var buf = new float[1024 * 2];
    for (int i = 0; i < 40; i++) eng.PostEvent(names[rnd.Next(names.Count)].id, (ulong)(i % 8 + 1), 0, 0);
    long a0 = GC.GetAllocatedBytesForCurrentThread(); int g0 = GC.CollectionCount(0);
    int frames = 48000 * 10;
    for (int f = 0; f < frames; f += 1024) { if (f % 48000 == 0) for (int i = 0; i < 4; i++) eng.PostEvent(names[rnd.Next(names.Count)].id, (ulong)(i + 1), 0, 0); eng.Render(buf, 1024); }
    long a1 = GC.GetAllocatedBytesForCurrentThread();
    Console.WriteLine($"mixing: {(a1 - a0) / 10 / 1024} KB allocated per second, {GC.CollectionCount(0) - g0} gen0 GCs in 10 s");
    // steady state: the same few events again (sources cached), and a mix with no new events
    var few = names.Take(20).ToList();
    for (int f = 0; f < frames; f += 1024) { if (f % 12000 == 0) eng.PostEvent(few[rnd.Next(few.Count)].id, 1, 0, 0); eng.Render(buf, 1024); }
    long a2 = GC.GetAllocatedBytesForCurrentThread();
    for (int f = 0; f < frames; f += 1024) { if (f % 12000 == 0) eng.PostEvent(few[rnd.Next(few.Count)].id, 1, 0, 0); eng.Render(buf, 1024); }
    long a3 = GC.GetAllocatedBytesForCurrentThread();
    Console.WriteLine($"repeat events (4/s, cached): {(a3 - a2) / 10 / 1024} KB per second");
    long inPost = 0, inRender = 0;
    for (int f = 0; f < frames; f += 1024)
    {
        long q0 = GC.GetAllocatedBytesForCurrentThread();
        if (f % 12000 == 0) eng.PostEvent(few[rnd.Next(few.Count)].id, 1, 0, 0);
        long q1 = GC.GetAllocatedBytesForCurrentThread();
        eng.Render(buf, 1024);
        inPost += q1 - q0; inRender += GC.GetAllocatedBytesForCurrentThread() - q1;
    }
    Console.WriteLine($"  of which PostEvent {inPost / 10 / 1024} KB/s, Render {inRender / 10 / 1024} KB/s");
    for (int f = 0; f < frames; f += 1024) eng.Render(buf, 1024);
    Console.WriteLine($"mixing only: {(GC.GetAllocatedBytesForCurrentThread() - a3) / 10 / 1024} KB per second");
    return;
}
if (args[0] == "allevents")
{
    var folder = Environment.GetEnvironmentVariable("AKBANKS");
    var eng = new Engine(48000);
    var log = new List<string>(); Engine.Logger = m => log.Add(m);
    eng.Media.Codebooks = Codebooks.Find(File.ReadAllBytes(Environment.GetEnvironmentVariable("AKLIB")));
    LoadBanks(eng, folder);
    var names = EventNames(folder);
    var buf = new float[48000 * 2 * 2]; int silent = 0, loud = 0, bad = 0, errs = 0; var sw = System.Diagnostics.Stopwatch.StartNew();
    var silentNames = new List<string>(); var loudNames = new List<string>();
    eng.Render(buf, 1024);
    foreach (var (id, name) in names)
    {
        if (Engine.Hash(name) != id) Console.WriteLine($"hash mismatch {name}");
        log.Clear();
        eng.PostEvent(id, 7, 0, 0);
        double peak = 0; bool nan = false;
        for (int k = 0; k < 2; k++)
        {
            eng.Render(buf, 48000);
            for (int i = 0; i < 96000; i++) { float x = buf[i]; if (float.IsNaN(x) || float.IsInfinity(x)) nan = true; else peak = Math.Max(peak, Math.Abs(x)); }
        }
        eng.StopAll(ulong.MaxValue); eng.Render(buf, 4800);
        if (nan) { bad++; Console.WriteLine($"NaN: {name}"); }
        if (peak < 1e-4) { silent++; silentNames.Add(name); }
        if (peak > 2) { loud++; loudNames.Add($"{name} ({peak:F1})"); }
        if (log.Count > 0) { errs++; if (errs <= 15) Console.WriteLine($"{name}: {string.Join(" | ", log.Distinct().Take(3))}"); }
    }
    Console.WriteLine($"{names.Count} events in {sw.Elapsed.TotalSeconds:F0}s: {silent} silent, {loud} peak>2, {bad} NaN, {errs} with engine messages");
    Console.WriteLine("silent (first 40): " + string.Join(", ", silentNames.Take(40)));
    // retry silent ones in a fresh engine: separates "needs a switch/state" from "muted by an earlier event"
    var aloneSilent = new List<string>(); var aloneOk = new List<string>();
    foreach (var name in silentNames)
    {
        var e2 = new Engine(48000); e2.Media.Codebooks = eng.Media.Codebooks;
        LoadBanks(e2, folder);
        e2.PostEvent(Engine.Hash(name), 7, 0, 0);
        double pk = 0; for (int k = 0; k < 2; k++) { e2.Render(buf, 48000); for (int i = 0; i < 96000; i++) pk = Math.Max(pk, Math.Abs(buf[i])); }
        (pk < 1e-4 ? aloneSilent : aloneOk).Add(name);
    }
    Console.WriteLine($"fresh engine: {aloneOk.Count} play, {aloneSilent.Count} still silent");
    Console.WriteLine("play when fresh: " + string.Join(", ", aloneOk));
    Console.WriteLine("still silent: " + string.Join(", ", aloneSilent));
    Console.WriteLine("loud: " + string.Join(", ", loudNames.Take(20)));
    return;
}
if (args[0] == "hash") { Console.WriteLine(Engine.Hash(args[1])); return; }
if (args[0] == "mdcttest")
{
    var rnd = new Random(1);
    foreach (var n in new[] { 256, 2048 })
    {
        var x = Enumerable.Range(0, n / 2).Select(_ => (float)(rnd.NextDouble() * 2 - 1)).ToArray();
        var a = new float[n]; var b = new float[n];
        new Mdct(n).Inverse(x, a); Mdct.Naive(x, b, n);
        Console.WriteLine($"N={n}: max diff {Enumerable.Range(0, n).Max(i => Math.Abs(a[i] - b[i])):G3}, max value {b.Max(Math.Abs):G3}");
    }
    return;
}
if (args[0] == "findcb")
{
    var books = Codebooks.Find(File.ReadAllBytes(args[1]));
    Console.WriteLine($"{books.Count} codebooks, {books.Sum(x => x.Length)} bytes; sizes of first five: {string.Join(",", books.Take(5).Select(x => x.Length))}");
    return;
}
if (args[0] == "decodeall")
{
    // akdump decodeall <folder>: decodes every embedded sound of every bank and every .wem in the folder (AKLIB = codebook source)
    var library = Codebooks.Find(File.ReadAllBytes(Environment.GetEnvironmentVariable("AKLIB")));
    int n = 0, failed = 0, shortN = 0; double secs = 0; var sw = System.Diagnostics.Stopwatch.StartNew();
    var codecs = new Dictionary<WemCodec, int>();
    void One(string what, byte[] data, int off, int size)
    {
        try
        {
            var w = Wem.Parse(data, off, size);
            codecs[w.Codec] = codecs.GetValueOrDefault(w.Codec) + 1;
            float[] pcm;
            if (w.Codec == WemCodec.ImaAdpcm) pcm = ImaAdpcm.DecodeAll(w);
            else if (w.Codec == WemCodec.Vorbis)
            {
                var dec = new VorbisDecoder(w, library); pcm = dec.DecodeAll();
                if (pcm.Length / w.Channels < dec.TotalSamples) { shortN++; if (shortN <= 5) Console.WriteLine($"{what}: short, {pcm.Length / w.Channels} of {dec.TotalSamples}"); }
            }
            else { failed++; if (failed <= 10) Console.WriteLine($"{what}: codec {w.Codec}"); return; }
            secs += pcm.Length / (double)w.Channels / w.SampleRate; n++;
        }
        catch (Exception e) { failed++; if (failed <= 10) Console.WriteLine($"{what}: {e.Message}"); }
    }
    foreach (var path in Directory.GetFiles(args[1], "*.bnk"))
    {
        var bk = Bank.Load(path);
        foreach (var kv in bk.Media) { int mo; var md = bk.ReadMedia(kv.Key, out mo); One(Path.GetFileName(path) + "/" + kv.Key, md, mo, kv.Value.Value); }
    }
    foreach (var path in Directory.GetFiles(args[1], "*.wem", SearchOption.AllDirectories)) { var d = File.ReadAllBytes(path); One(Path.GetFileName(path), d, 0, d.Length); }
    Console.WriteLine($"decoded {n} ({secs / 60:F0} min of audio in {sw.Elapsed.TotalSeconds:F0} s), {failed} failed, {shortN} short; codecs {string.Join(", ", codecs.Select(c => c.Key + " " + c.Value))}");
    return;
}
if (args[0] == "hircall")
{
    // akdump hircall <folder> [type]: parses every object of every bank in the folder; counts and first failures per type
    var ok = new Dictionary<HircType, int>(); var bad = new Dictionary<HircType, List<string>>();
    foreach (var path in Directory.GetFiles(args[1], "*.bnk"))
    {
        var bk = Bank.Load(path);
        foreach (var o in bk.Objects.Values)
        {
            if (args.Length > 2 && o.Type.ToString() != args[2]) continue;
            try { HircParser.Parse(o); ok[o.Type] = ok.GetValueOrDefault(o.Type) + 1; }
            catch (Exception e)
            {
                if (!bad.ContainsKey(o.Type)) bad[o.Type] = new List<string>();
                if (bad[o.Type].Count < 3) bad[o.Type].Add(Path.GetFileName(path) + ": " + e.Message + "\n      " + BitConverter.ToString(o.Data, o.Offset, Math.Min(o.Length, 200)).Replace("-", " ").ToLower());
                else bad[o.Type].Add("");
            }
        }
    }
    foreach (var t in ok.Keys.Union(bad.Keys).OrderBy(x => x)) Console.WriteLine($"{t}: {ok.GetValueOrDefault(t)} ok, {(bad.ContainsKey(t) ? bad[t].Count : 0)} failed");
    foreach (var kv in bad) foreach (var m in kv.Value.Where(m => m != "")) Console.WriteLine($"  {m}");
    return;
}
var bank = Bank.Load(args[1]);
if (args[0] == "info")
{
    Console.WriteLine($"bank v{bank.Version} id {bank.BankId}: {bank.Objects.Count} objects, {bank.Media.Count} media");
    foreach (var g in bank.Objects.Values.GroupBy(o => o.Type).OrderByDescending(g => g.Count())) Console.WriteLine($"  {g.Key}: {g.Count()}");
    return;
}
if (args[0] == "hirccheck")
{
    var ok = new Dictionary<HircType, int>(); var bad = new Dictionary<HircType, List<string>>();
    foreach (var o in bank.Objects.Values)
    {
        try { HircParser.Parse(o); ok[o.Type] = ok.GetValueOrDefault(o.Type) + 1; }
        catch (Exception e)
        {
            if (!bad.ContainsKey(o.Type)) bad[o.Type] = new List<string>();
            if (bad[o.Type].Count < 3) bad[o.Type].Add(e.Message + "\n      " + BitConverter.ToString(o.Data, o.Offset, Math.Min(o.Length, 160)).Replace("-", " ").ToLower());
            else bad[o.Type].Add("");
        }
    }
    foreach (var t in ok.Keys.Union(bad.Keys).OrderBy(x => x)) Console.WriteLine($"{t}: {ok.GetValueOrDefault(t)} ok, {(bad.ContainsKey(t) ? bad[t].Count : 0)} failed");
    foreach (var kv in bad) foreach (var m in kv.Value.Where(m => m != "")) Console.WriteLine($"  {m}");
    return;
}
if (args[0] == "wav")
{
    Directory.CreateDirectory(args[3]);
    var all = args[2].StartsWith("all-");
    var ids = all ? bank.Media.Keys.ToList() : args[2].Split(',').Select(uint.Parse).ToList();
    var libPath = Environment.GetEnvironmentVariable("AKLIB");
    var library = libPath != null ? Codebooks.Find(File.ReadAllBytes(libPath)) : null;
    var want = args[2] == "all-adpcm" ? WemCodec.ImaAdpcm : args[2] == "all-vorbis" ? WemCodec.Vorbis : WemCodec.Unknown;
    int failed = 0; var sw = System.Diagnostics.Stopwatch.StartNew(); double audioSec = 0;
    int n = 0; double worstClip = 0;
    foreach (var id in ids)
    {
        var m = bank.Media[id];
        int mo; var md = bank.ReadMedia(id, out mo);
        var w = Wem.Parse(md, mo, m.Value);
        if (all && w.Codec != want) continue;
        float[] pcm;
        if (w.Codec == WemCodec.ImaAdpcm) pcm = ImaAdpcm.DecodeAll(w);
        else if (w.Codec == WemCodec.Vorbis && library != null)
        {
            try { var dec = new VorbisDecoder(w, library); pcm = dec.DecodeAll(); if (pcm.Length / w.Channels < dec.TotalSamples) Console.WriteLine($"{id}: short, {pcm.Length / w.Channels} of {dec.TotalSamples}"); }
            catch (Exception e) { Console.WriteLine($"{id}: {e.Message}"); failed++; continue; }
        }
        else { Console.WriteLine($"{id}: {w.Codec} not decoded (set AKLIB for Vorbis)"); continue; }
        audioSec += pcm.Length / (double)w.Channels / w.SampleRate;
        if (!all) Console.WriteLine($"{id}: float peak {pcm.Max(Math.Abs):F3}, rms {Math.Sqrt(pcm.Average(x => (double)x * x)):F4}, {pcm.Length / w.Channels / (double)w.SampleRate:F1}s");
        double clip = pcm.Count(x => Math.Abs(x) > 0.999f) / (double)pcm.Length; worstClip = Math.Max(worstClip, clip);
        if (!all || n < 20) WriteWav(Path.Combine(args[3], $"{id}.wav"), pcm, w.Channels, w.SampleRate);
        n++;
    }
    Console.WriteLine($"decoded {n} sounds ({audioSec:F0} s of audio in {sw.Elapsed.TotalSeconds:F1} s), {failed} failed, worst clipped fraction {worstClip:P3}");
}

// Enter the Gungeon: Init.bnk and SFX.bnk, events in SoundbanksInfo.xml. Risk of Rain 2: Init.bnk then every other
// bank, events in one <bank>.txt per bank, streamed sounds in Media/.
static void LoadBanks(Engine eng, string folder)
{
    eng.LoadBank(Bank.Load(Path.Combine(folder, "Init.bnk")));
    var rest = File.Exists(Path.Combine(folder, "SFX.bnk")) ? new[] { Path.Combine(folder, "SFX.bnk") }
        : Directory.GetFiles(folder, "*.bnk").Where(f => !Path.GetFileName(f).Equals("Init.bnk", StringComparison.OrdinalIgnoreCase)).ToArray();
    foreach (var b in rest) eng.LoadBank(Bank.Load(b));
    if (Directory.Exists(Path.Combine(folder, "Media"))) eng.Media.StreamFolder = Path.Combine(folder, "Media");
}

static List<(uint id, string name)> EventNames(string folder)
{
    var xml = Path.Combine(folder, "SoundbanksInfo.xml");
    if (File.Exists(xml))
        return System.Text.RegularExpressions.Regex.Matches(File.ReadAllText(xml), @"<Event Id=""(\d+)"" Name=""([^""]+)""").Select(m => (id: uint.Parse(m.Groups[1].Value), name: m.Groups[2].Value)).ToList();
    var list = new List<(uint, string)>(); var seen = new HashSet<uint>();
    foreach (var txt in Directory.GetFiles(folder, "*.txt"))
    {
        bool inEvents = false;
        foreach (var line in File.ReadAllLines(txt))
        {
            if (line.Length > 0 && line[0] != '	') { inEvents = line.StartsWith("Event	"); continue; }
            if (!inEvents) continue;
            var f = line.Split('	');
            if (f.Length > 2 && uint.TryParse(f[1], out var id) && seen.Add(id)) list.Add((id, f[2]));
        }
    }
    return list;
}

static void WriteWav(string path, float[] pcm, int ch, int rate)
{
    using var f = new BinaryWriter(File.Create(path));
    f.Write("RIFF"u8); f.Write(36 + pcm.Length * 2); f.Write("WAVEfmt "u8); f.Write(16); f.Write((short)1); f.Write((short)ch);
    f.Write(rate); f.Write(rate * ch * 2); f.Write((short)(ch * 2)); f.Write((short)16); f.Write("data"u8); f.Write(pcm.Length * 2);
    foreach (var s in pcm) f.Write((short)Math.Clamp((int)(s * 32767), -32768, 32767));
}
