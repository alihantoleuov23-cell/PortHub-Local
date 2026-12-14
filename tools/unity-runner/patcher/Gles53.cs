using System.Text;
using System.Text.RegularExpressions;
using K4os.Compression.LZ4;

/// <summary>
/// scripts/unity53_gles3.py for the device: OpenGL ES 3 programs for Unity 5.3 shaders that only have Direct3D ones.
/// A Unity 5.3 shader is ShaderLab text (m_Script) whose passes list their programs by API, plus an LZ4 blob of
/// subprograms (keywords, code, and a trailer with the constants by constant buffer and the bindings). Each pass's
/// D3D11 vertex/fragment pairs are translated with shaderxlat and stored the way Unity 5.3's own GLES3 shaders are:
/// the combined program in a vertex subprogram, an empty fragment one next to it, no parameter tables (the player
/// finds uniforms and attributes by name), Unity's names in the GLSL. Kept in step with the Python script.
/// </summary>
static partial class Gles3
{
    const int VERSION53 = 201509030;

    sealed record Sub53(int Index, string[] Kws);
    sealed record Trailer53(int Src, OrderedDictionary<string, Cb> Cbs, Dictionary<string, int> CbBind, OrderedDictionary<string, Bind> Tex);

    static List<byte[]> ReadBlob53(byte[] blob, int size)
    {
        var raw = new byte[size];
        if (LZ4Codec.Decode(blob, raw) != size) throw new Exception("shader blob: bad LZ4 data");
        int n = I32(raw, 0);
        var list = new List<byte[]>(n);
        for (int i = 0; i < n; i++) list.Add(raw.AsSpan((int)U32(raw, 4 + 8 * i), (int)U32(raw, 8 + 8 * i)).ToArray());
        return list;
    }

    static byte[] WriteBlob53(List<byte[]> entries)
    {
        var o = new Bytes().I(entries.Count);
        int at = 4 + 8 * entries.Count;
        foreach (var e in entries) { o.I(at, e.Length); at += e.Length; }
        foreach (var e in entries) o.B(e);
        return o.Get();
    }

    static (string[] kws, byte[] code, Trailer53 tr) ParseSub53(byte[] b)
    {
        int nkw = I32(b, 20), p = 24;
        var kws = new string[nkw];
        for (int i = 0; i < nkw; i++) (kws[i], p) = RStr(b, p);
        int cl = I32(b, p); var code = b.AsSpan(p + 4, cl).ToArray(); p = (p + 4 + cl + 3) & ~3;
        var tr = new Trailer53(0, new(), new(), new());
        if (p + 4 > b.Length) return (kws, code, tr);
        int src = I32(b, p); p += 4;
        int nch = I32(b, p); p += 4 + 8 * nch;
        int ng = I32(b, p); p += 4;
        for (int g = 0; g < ng; g++)
        {
            string gn; (gn, p) = RStr(b, p);
            var c = new Cb { Size = I32(b, p) }; int np = I32(b, p + 4); p += 8;
            for (int i = 0; i < np; i++)
            {
                string pn; (pn, p) = RStr(b, p);
                int arr = I32(b, p + 16);
                c.Vars[pn] = new Param(pn, I32(b, p), I32(b, p + 4), I32(b, p + 8), I32(b, p + 12), arr > 1 ? arr : 0, I32(b, p + 20));
                p += 24;
            }
            if (gn != "") tr.Cbs[gn] = c;
        }
        int nb = I32(b, p); p += 4;
        for (int i = 0; i < nb; i++)
        {
            string bn; (bn, p) = RStr(b, p);
            int kind = I32(b, p), index = I32(b, p + 4), packed = I32(b, p + 8); p += 12;
            if (kind == 0) tr.Tex[bn] = new Bind(bn, 0, index, packed >> 8, (packed & 0xFF) << 1);
            else if (kind == 1) tr.CbBind[bn] = index;
        }
        return (kws, code, tr with { Src = src });
    }

    static byte[] WriteSub53(IEnumerable<string> kws, byte[] code, int src)
    {
        var k = kws.ToList();
        var o = new Bytes().I(VERSION53, GLES3_TYPE, 0, 0, 0, k.Count);
        foreach (var s in k) o.S(s);
        return o.I(code.Length).B(code).Pad().I(src, 0, 1, 0, 0, 0, 0).Get();   // no channels; one empty group; no bindings
    }

    static readonly Regex Prog53 = new("Program \"(vp|fp)\" \\{\n((?:SubProgram \"[^\"]*\" \\{\n(?:[^}]*\n)*?\\}\n)*)\\}\n");
    static readonly Regex SubP53 = new("SubProgram \"(\\w+) \" \\{\n(?:[^}]*\n)*?GpuProgramIndex (\\d+)\n\\}\n");
    static readonly Regex MtxDecl = new(@"uniform\s+((?:(?:highp|mediump|lowp)\s+)?)vec4 hlslcc_mtx4x4(\w+)\[(\d+)\];");
    static readonly Regex MtxUse = new(@"hlslcc_mtx4x4(\w+)\[([^\[\]]+)\]");

    /// <summary>HLSLcc's GLSL in Unity 5.3's conventions: plain mat4 uniforms, no explicit locations.</summary>
    static byte[] Unity53Glsl(byte[] glsl)
    {
        var s = Txt(glsl);
        var arrays = new Dictionary<string, int>();
        s = MtxDecl.Replace(s, m =>
        {
            int n = int.Parse(m.Groups[3].Value) / 4; arrays[m.Groups[2].Value] = n;
            return $"uniform {m.Groups[1].Value}mat4 {m.Groups[2].Value}" + (n > 1 ? $"[{n}];" : ";");
        });
        s = MtxUse.Replace(s, m =>
        {
            string name = m.Groups[1].Value, ix = m.Groups[2].Value.Trim();
            if (arrays.GetValueOrDefault(name, 1) == 1) return $"{name}[{ix}]";
            if (Regex.IsMatch(ix, @"^\d+$")) { int k = int.Parse(ix); return $"{name}[{k / 4}][{k % 4}]"; }
            return $"{name}[({ix}) / 4][({ix}) % 4]";
        });
        s = Regex.Replace(s, @"UNITY_LOCATION\(\d+\)\s*", "");
        int v0 = s.IndexOf("#ifdef VERTEX", StringComparison.Ordinal), f0 = s.IndexOf("#ifdef FRAGMENT", StringComparison.Ordinal);
        var vs = Regex.Replace(s[v0..f0], @"layout\(location = \d+\)\s*", "");
        var fs = Regex.Replace(s[f0..], @"layout\(location = \d+\)\s*(in )", "$1");
        return MatchInterpolation(Bin(s[..v0] + vs + fs));
    }

    static Sub53? Best53(List<Sub53> variants, HashSet<string> state)
    {
        Sub53? best = null;
        foreach (var v in variants)
            if (v.Kws.All(state.Contains) && (best == null || v.Kws.Length > best.Kws.Length)) best = v;
        return best;
    }

    /// <summary>A Unity 5 Shader object: m_Name, m_Script, m_PathName, decompressedSize, m_SubProgramBlob, then the rest.</summary>
    sealed class Shader53
    {
        public readonly byte[] Old; public readonly string Script; public readonly int DSize; public readonly byte[] Blob;
        readonly int nameEnd, pathAt, pathEnd, restAt;
        public Shader53(byte[] d)
        {
            Old = d;
            int Skip(int p) => (p + 4 + I32(d, p) + 3) & ~3;
            nameEnd = Skip(0);
            Script = Encoding.UTF8.GetString(d, nameEnd + 4, I32(d, nameEnd));
            pathAt = Skip(nameEnd); pathEnd = Skip(pathAt);
            DSize = I32(d, pathEnd);
            int bl = I32(d, pathEnd + 4);
            Blob = d.AsSpan(pathEnd + 8, bl).ToArray();
            restAt = (pathEnd + 8 + bl + 3) & ~3;
        }
        public byte[] With(string script, int dsize, byte[] blob) =>
            new Bytes().B(Old[..nameEnd]).S(script).B(Old[pathAt..pathEnd]).I(dsize, blob.Length).B(blob).Pad().B(Old[restAt..]).Get();
    }

    sealed record Combo53(string[] Eff, int V, int F);

    sealed class ShaderJob53(UnityFile.Obj obj, string work, string tag)
    {
        Shader53 sh = null!;
        List<byte[]> entries = null!;
        readonly Dictionary<(int, int), string> pairs = new();
        readonly HashSet<string> skipped = new();
        readonly List<(Match vm, Match fm, List<Combo53> combos)> plan = new();
        public string Name => Regex.Match(sh.Script, "Shader \"([^\"]+)\"").Groups[1].Value;

        public bool Plan(List<string> jobs)
        {
            sh = new Shader53(obj.Data);
            var s = sh.Script;
            if (!s.Contains("SubProgram \"d3d11 \"") || s.Contains("SubProgram \"gles3 \"")) return false;
            entries = ReadBlob53(sh.Blob, sh.DSize);
            Match? pend = null;
            foreach (Match m in Prog53.Matches(s))
            {
                if (m.Groups[1].Value == "vp") { pend = m; continue; }
                if (pend == null) continue;
                var vm = pend; pend = null;
                List<Sub53> Subs(Match pm) => SubP53.Matches(pm.Groups[2].Value).Where(x => x.Groups[1].Value == "d3d11")
                    .Select(x => { int i = int.Parse(x.Groups[2].Value); return new Sub53(i, ParseSub53(entries[i]).kws); }).ToList();
                var vl = Subs(vm); var fl = Subs(m);
                if (vl.Count == 0 || fl.Count == 0) continue;
                var states = new HashSet<string>();
                var stateSets = new List<SortedSet<string>>();
                void Add(IEnumerable<string> k) { var ss = new SortedSet<string>(k, StringComparer.Ordinal); if (states.Add(string.Join("\n", ss))) stateSets.Add(ss); }
                foreach (var v in vl) Add(v.Kws);
                foreach (var f in fl) Add(f.Kws);
                if (vl.Count * fl.Count <= MAX_PAIRS) foreach (var v in vl) foreach (var f in fl) Add(v.Kws.Concat(f.Kws));
                stateSets.Sort((a, b) => a.Count != b.Count ? a.Count - b.Count : Lexi53(a, b));
                var combos = new List<Combo53>(); var seen = new HashSet<string>();
                foreach (var st in stateSets)
                {
                    var set = st.ToHashSet();
                    var v = Best53(vl, set); var f = Best53(fl, set);
                    if (v == null || f == null) continue;
                    var eff = v.Kws.Concat(f.Kws).Distinct().OrderBy(x => x, StringComparer.Ordinal).ToArray();
                    if (!seen.Add(string.Join("\n", eff))) continue;
                    var key = (v.Index, f.Index);
                    if (!pairs.ContainsKey(key))
                    {
                        var pre = Path.Combine(work, $"{tag}_{pairs.Count}"); pairs[key] = pre;
                        try
                        {
                            foreach (var (ix, suffix) in new[] { (v.Index, ".vs"), (f.Index, ".ps") })
                            {
                                var (_, code, tr) = ParseSub53(entries[ix]);
                                CheckSupported(code);
                                var sp = new StageParamsT(tr.Cbs, tr.CbBind, tr.Tex);
                                File.WriteAllBytes(pre + suffix, DxbcWithRdef(code, BuildRdef(sp, ShaderMajor(code))));
                            }
                            jobs.Add($"{pre}.vs\t{pre}.ps\t{pre}");
                        }
                        catch (Unsupported) { skipped.Add(pre); }
                    }
                    combos.Add(new Combo53(eff, v.Index, f.Index));
                }
                plan.Add((vm, m, combos));
            }
            return plan.Count > 0;
        }

        public (int made, int failed) Finish()
        {
            var s = sh.Script; var all = new List<byte[]>(entries); int made = 0, failed = 0;
            var edits = new List<(int pos, string txt)>();
            foreach (var (vm, fm, combos) in plan)
            {
                var vtxt = new StringBuilder(); var ftxt = new StringBuilder();
                foreach (var c in combos)
                {
                    var pre = pairs[(c.V, c.F)];
                    if (!File.Exists(pre + ".glsl")) { failed++; continue; }
                    var glsl = Unity53Glsl(File.ReadAllBytes(pre + ".glsl"));
                    int src = ParseSub53(entries[c.V]).tr.Src;
                    all.Add(WriteSub53(c.Eff, glsl, src)); vtxt.Append($"SubProgram \"gles3 \" {{\nGpuProgramIndex {all.Count - 1}\n}}\n");
                    all.Add(WriteSub53(c.Eff, [], 0)); ftxt.Append($"SubProgram \"gles3 \" {{\nGpuProgramIndex {all.Count - 1}\n}}\n");
                    made++;
                }
                if (vtxt.Length > 0) { edits.Add((vm.Groups[2].Index + vm.Groups[2].Length, vtxt.ToString())); edits.Add((fm.Groups[2].Index + fm.Groups[2].Length, ftxt.ToString())); }
            }
            foreach (var pre in pairs.Values) foreach (var ext in new[] { ".glsl", ".json", ".err" }) File.Delete(pre + ext);
            if (made == 0) return (0, failed);
            foreach (var (pos, txt) in edits.OrderByDescending(e => e.pos)) s = s[..pos] + txt + s[pos..];
            var raw = WriteBlob53(all);
            var comp = new byte[LZ4Codec.MaximumOutputSize(raw.Length)];
            int cl = LZ4Codec.Encode(raw, comp, LZ4Level.L09_HC);
            obj.Data = sh.With(s, raw.Length, comp[..cl]);
            return (made, failed);
        }

        static int Lexi53(SortedSet<string> a, SortedSet<string> b)
        {
            using var x = a.GetEnumerator(); using var y = b.GetEnumerator();
            while (x.MoveNext() && y.MoveNext()) { int c = string.CompareOrdinal(x.Current, y.Current); if (c != 0) return c; }
            return 0;
        }
    }

    /// <summary>Adds GLES3 programs to a Unity 5 file's shaders.</summary>
    static (bool changed, string summary) ConvertFile53(string exe, string work, UnityFile uf, string tag)
    {
        var jobs = new List<string>(); var sj = new List<ShaderJob53>();
        for (int oi = 0; oi < uf.Objects.Count; oi++)
        {
            var o = uf.Objects[oi];
            if (o.ClassId != 48) continue;
            var j = new ShaderJob53(o, work, $"{tag}_{oi}");
            if (j.Plan(jobs)) sj.Add(j);
        }
        if (sj.Count == 0) return (false, "no D3D11-only shaders");
        RunJobs(exe, Path.Combine(work, $"jobs_{tag}"), jobs);
        int tot = 0, bad = 0;
        foreach (var j in sj)
        {
            var (made, failed) = j.Finish();
            tot += made; bad += failed;
            if (failed > 0) Console.WriteLine($"   {j.Name} : {failed} variants failed");
        }
        return (tot > 0, $"{sj.Count} shaders, {tot} GLES3 variants, {bad} failed");
    }
}
