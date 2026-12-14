# Edit BuildSettings in globalgamemanagers.
# usage: patch_buildsettings.py <globalgamemanagers> key=value ...   (lists: key=11,21)
# Same-length edits are made in place (for Unity 2017, where a full UnityPy re-save corrupts the file).
# A list edit changes the object's length; that needs a full re-save, which works for Unity 2022 files.
# Unity versions are read from the file; set UNITY_VERSION for files with a stripped version ("2022.3f1").
import os, sys, UnityPy
if os.environ.get('UNITY_VERSION'): UnityPy.config.FALLBACK_UNITY_VERSION = os.environ['UNITY_VERSION']
p = sys.argv[1]; env = UnityPy.load(p)
kv = dict(a.split('=', 1) for a in sys.argv[2:])
raw = open(p, 'rb').read(); out = bytearray(raw)
for o in env.objects:
    if o.type.name != 'BuildSettings': continue
    old = o.get_raw_data(); t = o.read_typetree()
    for k, v in kv.items():
        cur = t[k]
        if isinstance(cur, list): t[k] = [int(x) for x in v.split(',') if x]
        elif isinstance(cur, bool): t[k] = v.lower() == 'true'
        else: t[k] = type(cur)(v)
        print(k, cur, '->', t[k])
    new = o.save_typetree(t)
    if len(new) == len(old):
        i = raw.find(old); assert i >= 0 and raw.find(old, i + 1) < 0
        out[i:i + len(old)] = new
    else:
        out = list(env.files.values())[0].save()
open(p, 'wb').write(out); print('written', p)
