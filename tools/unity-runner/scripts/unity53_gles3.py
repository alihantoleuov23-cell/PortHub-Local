# Add OpenGL ES 3 programs to Unity 5.3 shaders that only have Direct3D programs (Windows builds).
#
# usage: unity53_gles3.py <shaderxlat.exe> <work dir> <serialized file> [more files...]
#
# Unity 5.3 keeps a shader as ShaderLab text (m_Script) whose passes list their programs by API
# ('SubProgram "d3d11 " { GpuProgramIndex N }'), plus an LZ4 blob of subprograms. Each subprogram holds its
# keywords, its code and a trailer with the vertex channels, the constants by constant buffer and the bindings.
# For every pass, each D3D11 vertex/fragment pair is translated to GLSL ES 3.0 with HLSLcc (shaderxlat, the same
# tool as unity_gles3.py) and stored the way Unity 5.3's own GLES3 shaders are: the combined program
# ("#ifdef VERTEX ... #ifdef FRAGMENT") in a vertex subprogram, an empty fragment subprogram next to it, and no
# parameter tables: the GLES player finds uniforms and attributes by name when it links the program, so the GLSL
# must use Unity's names (plain mat4 uniforms, in_POSITION0, ...). Files are rewritten in place.
import os, sys, struct, re, json
import lz4.block, UnityPy
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from unity_gles3 import build_rdef, dxbc_with_rdef, check_supported, shader_major, run_jobs, match_interpolation

UnityPy.config.FALLBACK_UNITY_VERSION = os.environ.get('UNITY_VERSION', '5.3.2f1')
VERSION = 201509030
VS_TYPES, PS_TYPES = (15, 16), (17, 18)    # D3D11 vertex SM4/5, fragment SM4/5
GLES3_TYPE = 4
MAX_PAIRS = 4096


def rstr(b, p):
    n = struct.unpack_from('<i', b, p)[0]; return b[p + 4:p + 4 + n].decode('utf-8', 'replace'), (p + 4 + n + 3) & ~3


def wstr(s):
    b = s.encode(); return struct.pack('<i', len(b)) + b + b'\0' * ((-len(b)) % 4)


def read_blob(t):
    raw = lz4.block.decompress(bytes(t['m_SubProgramBlob']), uncompressed_size=t['decompressedSize'])
    n = struct.unpack_from('<I', raw, 0)[0]
    return [raw[o:o + l] for o, l in (struct.unpack_from('<2I', raw, 4 + 8 * i) for i in range(n))]


def write_blob(entries):
    head = 4 + 8 * len(entries); out = bytearray(); idx = []
    for e in entries: idx.append((head + len(out), len(e))); out += e
    return struct.pack('<I', len(entries)) + b''.join(struct.pack('<2I', *x) for x in idx) + bytes(out)


def parse_sub(b):
    # -> type, keywords, code, trailer dict
    ver, ptype, s0, s1, s2, nkw = struct.unpack_from('<6i', b, 0); p = 24; kws = []
    for _ in range(nkw): s, p = rstr(b, p); kws.append(s)
    cl = struct.unpack_from('<i', b, p)[0]; code = b[p + 4:p + 4 + cl]; p = (p + 4 + cl + 3) & ~3
    tr = dict(src=0, cbs={}, cbbind={}, tex={})
    if p + 4 > len(b): return ptype, kws, code, tr
    tr['src'] = struct.unpack_from('<i', b, p)[0]; p += 4
    nch = struct.unpack_from('<i', b, p)[0]; p += 4 + 8 * nch
    ng = struct.unpack_from('<i', b, p)[0]; p += 4
    for _ in range(ng):
        gn, p = rstr(b, p); size, npar = struct.unpack_from('<2i', b, p); p += 8; vars_ = {}
        for _ in range(npar):
            pn, p = rstr(b, p); ty, rows, cols, mat, arr, off = struct.unpack_from('<6i', b, p); p += 24
            vars_[pn] = dict(name=pn, type=ty, rows=rows, cols=cols, matrix=mat, array=arr if arr > 1 else 0, offset=off)
        if gn: tr['cbs'][gn] = dict(size=size, vars=vars_)
    nb = struct.unpack_from('<i', b, p)[0]; p += 4
    for _ in range(nb):
        bn, p = rstr(b, p); kind, index, packed = struct.unpack_from('<3i', b, p); p += 12
        if kind == 0: tr['tex'][bn] = dict(name=bn, index=index, sampler=packed >> 8, dim=(packed & 0xFF) << 1)
        elif kind == 1: tr['cbbind'][bn] = index
    return ptype, kws, code, tr


def write_sub(kws, code, src):
    out = struct.pack('<6i', VERSION, GLES3_TYPE, 0, 0, 0, len(kws)) + b''.join(wstr(k) for k in kws)
    out += struct.pack('<i', len(code)) + code + b'\0' * ((-len(code)) % 4)
    return out + struct.pack('<7i', src, 0, 1, 0, 0, 0, 0)   # channels: none; one empty group; no bindings


# ---- ShaderLab text ----------------------------------------------------------------------------------------
PROG = re.compile(r'Program "(vp|fp)" \{\n((?:SubProgram "[^"]*" \{\n(?:[^}]*\n)*?\}\n)*)\}\n')
SUBP = re.compile(r'SubProgram "(\w+) " \{\n(?:[^}]*\n)*?GpuProgramIndex (\d+)\n\}\n')


def passes(script):
    # [(vp match, fp match)] in order; a pass has at most one of each, vp first
    out = []; pend = None
    for m in PROG.finditer(script):
        if m.group(1) == 'vp': pend = m
        elif pend is not None: out.append((pend, m)); pend = None
    return out


def best(variants, state):
    # largest keyword subset of the state (Unity picks the closest match)
    r = None
    for v in variants:
        if set(v[1]) <= state and (r is None or len(v[1]) > len(r[1])): r = v
    return r


# ---- GLSL in Unity 5.3's conventions -----------------------------------------------------------------------
MTX_DECL = re.compile(r'uniform\s+((?:(?:highp|mediump|lowp)\s+)?)vec4 hlslcc_mtx4x4(\w+)\[(\d+)\];')
MTX_USE = re.compile(r'hlslcc_mtx4x4(\w+)\[([^\[\]]+)\]')


def unity53_glsl(glsl):
    s = glsl.decode('utf-8', 'replace')
    arrays = {}
    def decl(m):
        n = int(m.group(3)) // 4; arrays[m.group(2)] = n
        return f'uniform {m.group(1)}mat4 {m.group(2)}' + (f'[{n}];' if n > 1 else ';')
    s = MTX_DECL.sub(decl, s)
    def use(m):
        name, ix = m.group(1), m.group(2).strip()
        if arrays.get(name, 1) == 1: return f'{name}[{ix}]'
        if re.fullmatch(r'\d+', ix): k = int(ix); return f'{name}[{k // 4}][{k % 4}]'
        return f'{name}[({ix}) / 4][({ix}) % 4]'
    s = MTX_USE.sub(use, s)
    # Unity 5.3 binds vertex attributes by name and samplers by uniform name; explicit locations are newer.
    s = re.sub(r'UNITY_LOCATION\(\d+\)\s*', '', s)
    v0 = s.index('#ifdef VERTEX'); f0 = s.index('#ifdef FRAGMENT')
    vs = re.sub(r'layout\(location = \d+\)\s*', '', s[v0:f0])
    fs = s[f0:]
    fs = re.sub(r'layout\(location = \d+\)\s*(in )', r'\1', fs)
    return match_interpolation((s[:v0] + vs + fs).encode())


# ---- writing ----------------------------------------------------------------------------------------------
# UnityPy loses every unchanged object when it writes a format-15 file, so the file is rebuilt here: object data
# 8-byte aligned in the original order, each object's start and size patched in the metadata table.
def shader_bytes(old, script, dsize, blob):
    # Shader (5.3): m_Name, m_Script, m_PathName, decompressedSize, m_SubProgramBlob, then m_Dependencies and
    # m_ShaderIsBaked, which are kept as they were.
    def skip_str(p): n = struct.unpack_from('<i', old, p)[0]; return (p + 4 + n + 3) & ~3
    name_end = skip_str(0); path_at = skip_str(name_end); p = skip_str(path_at) + 4
    n = struct.unpack_from('<i', old, p)[0]; p = (p + 4 + n + 3) & ~3
    out = old[:name_end] + wstr(script) + old[path_at:skip_str(path_at)] + struct.pack('<Ii', dsize, len(blob)) + blob
    out += b'\0' * ((-len(out)) % 4)
    return out + old[p:]


def save_file(path, env, changed):
    d = open(path, 'rb').read()
    ver = struct.unpack_from('>I', d, 8)[0]
    if ver >= 22: raise ValueError('format 22+ not handled here')
    data_off = struct.unpack_from('>I', d, 12)[0]; head = bytearray(d[:data_off])
    objs = sorted(env.objects, key=lambda o: o.byte_start); out = bytearray()
    for o in objs:
        start = o.byte_start - data_off; key = struct.pack('<qII', o.path_id, start, o.byte_size); at = head.find(key)
        if at < 0 or head.find(key, at + 1) >= 0: raise ValueError(f'object {o.path_id} not found once in the table')
        out += b'\0' * ((-len(out)) % 8)
        body = changed.get(o.path_id) or d[o.byte_start:o.byte_start + o.byte_size]
        struct.pack_into('<II', head, at + 8, len(out), len(body)); out += body
    struct.pack_into('>I', head, 4, len(head) + len(out))
    open(path, 'wb').write(bytes(head) + bytes(out))


# ---- per shader --------------------------------------------------------------------------------------------
class ShaderJob:
    def __init__(self, obj, work, tag):
        self.obj = obj; self.t = obj.read_typetree(); self.work = work; self.tag = tag
        self.pairs = {}; self.plan_ = []; self.reasons = {}; self.skipped = set()

    def plan(self, jobs):
        s = self.t['m_Script']
        if not s or 'SubProgram "d3d11 "' not in s or 'SubProgram "gles3 "' in s: return False
        self.entries = read_blob(self.t); subs = {}
        for vm, fm in passes(s):
            vl = [(int(i), *parse_sub(self.entries[int(i)])[1::2]) for a, i in SUBP.findall(vm.group(2)) if a == 'd3d11']
            fl = [(int(i), *parse_sub(self.entries[int(i)])[1::2]) for a, i in SUBP.findall(fm.group(2)) if a == 'd3d11']
            vl = [(i, k) for i, k, _ in vl]; fl = [(i, k) for i, k, _ in fl]
            if not vl or not fl: continue
            states = {frozenset(k) for _, k in vl} | {frozenset(k) for _, k in fl}
            if len(vl) * len(fl) <= MAX_PAIRS: states |= {frozenset(a) | frozenset(b) for _, a in vl for _, b in fl}
            combos = []; seen = set()
            for st in sorted(states, key=lambda x: (len(x), sorted(x))):
                v = best(vl, set(st)); f = best(fl, set(st))
                if v is None or f is None: continue
                eff = tuple(sorted(set(v[1]) | set(f[1])))
                if eff in seen: continue
                seen.add(eff); key = (v[0], f[0])
                if key not in self.pairs:
                    pre = os.path.join(self.work, f'{self.tag}_{len(self.pairs)}'); self.pairs[key] = pre
                    try:
                        for ix, suffix in ((v[0], '.vs'), (f[0], '.ps')):
                            _, _, code, tr = parse_sub(self.entries[ix])
                            check_supported(code)
                            dx, _ = dxbc_with_rdef(code, build_rdef(tr['cbs'], tr['cbbind'], tr['tex'], [], shader_major(code)))
                            open(pre + suffix, 'wb').write(dx)
                        jobs.append(f'{pre}.vs\t{pre}.ps\t{pre}')
                    except ValueError as e:
                        self.reasons[str(e)] = self.reasons.get(str(e), 0) + 1; self.skipped.add(pre)
                combos.append((list(eff), key))
            self.plan_.append((vm, fm, combos))
        return bool(self.plan_)

    def finish(self):
        s = self.t['m_Script']; entries = list(self.entries); made = failed = 0; edits = []
        for vm, fm, combos in self.plan_:
            vtxt = ftxt = ''
            for eff, key in combos:
                pre = self.pairs[key]
                if not os.path.exists(pre + '.glsl'):
                    failed += 1
                    if pre not in self.skipped:
                        err = open(pre + '.err', errors='replace').read().strip().splitlines()[:1] if os.path.exists(pre + '.err') else []
                        r = 'translator: ' + (err[0][:120] if err else 'no output'); self.reasons[r] = self.reasons.get(r, 0) + 1
                    continue
                glsl = unity53_glsl(open(pre + '.glsl', 'rb').read())
                src = parse_sub(self.entries[key[0]])[3]['src']
                entries.append(write_sub(eff, glsl, src)); vtxt += f'SubProgram "gles3 " {{\nGpuProgramIndex {len(entries) - 1}\n}}\n'
                entries.append(write_sub(eff, b'', 0)); ftxt += f'SubProgram "gles3 " {{\nGpuProgramIndex {len(entries) - 1}\n}}\n'
                made += 1
            if vtxt: edits += [(vm.end(2), vtxt), (fm.end(2), ftxt)]
        if not made: return 0, failed
        for pos, txt in sorted(edits, reverse=True): s = s[:pos] + txt + s[pos:]
        raw = write_blob(entries)
        self.t['m_Script'] = s; self.t['decompressedSize'] = len(raw)
        c = lz4.block.compress(raw, store_size=False, mode='high_compression')
        self.new_data = shader_bytes(self.obj.get_raw_data(), s, len(raw), c)
        return made, failed


def main():
    exe, work = sys.argv[1], sys.argv[2]; os.makedirs(work, exist_ok=True)
    for fi, path in enumerate(sys.argv[3:]):
        env = UnityPy.load(path); jobs = []; sj = []
        for oi, o in enumerate(o for o in env.objects if o.type.name == 'Shader'):
            j = ShaderJob(o, work, f'f{fi}_{oi}')
            if j.plan(jobs): sj.append(j)
        if not sj: print(path, ': no D3D11-only shaders'); continue
        if jobs: run_jobs(exe, os.path.join(work, f'jobs{fi}.txt'), jobs)
        tot = bad = 0
        for j in sj:
            made, failed = j.finish(); tot += made; bad += failed
            if failed or j.reasons:
                name = re.search(r'Shader "([^"]+)"', j.t['m_Script']).group(1)
                print('  ', name, ':', failed, 'variants failed;', '; '.join(f'{r} x{n}' for r, n in sorted(j.reasons.items(), key=lambda kv: -kv[1])))
        save_file(path, env, {j.obj.path_id: j.new_data for j in sj if getattr(j, 'new_data', None)})
        print(path, ':', len(sj), 'shaders,', tot, 'GLES3 variants,', bad, 'failed')
        if not os.environ.get('KEEP_WORK'):
            for f in os.listdir(work):
                if f.startswith(f'f{fi}_'): os.remove(os.path.join(work, f))


if __name__ == '__main__':
    main()
