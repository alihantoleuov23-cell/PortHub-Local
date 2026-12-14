"""Lay out a desktop Unity Mono game's data as an Android Mono player's assets/bin/Data.
usage: prepare.py GAME_DATA UNITY_ANDROID_SUPPORT OUT_ASSETS [CLASSLIBS]

CLASSLIBS: for Windows builds of Unity 2018+, the Editor's MonoBleedingEdge/lib/mono/unityjit-linux folder
(same Unity version). Windows builds ship the unityjit-win32 class libraries, which call Windows APIs.

Works for Linux builds of Unity 2017.4 (old Mono, "Mono" folder inside the data folder) and for
Windows or Linux builds of Unity 2018+ (MonoBleedingEdge folder next to the data folder)."""
import os, shutil, struct, sys
game, unity, out = sys.argv[1:4]
classlibs = sys.argv[4] if len(sys.argv) > 4 else None
data = os.path.join(out, 'bin', 'Data')
if os.path.isdir(data): shutil.rmtree(data)
skip_top = {'Plugins', 'Mono', 'MonoBleedingEdge', 'x86', 'x86_64'}
for root, dirs, files in os.walk(game):
    rel = os.path.relpath(root, game)
    if rel.split(os.sep)[0] in skip_top: continue
    for f in files:
        if f.endswith(('.mdb', '.pdb')) or f == 'output_log.txt': continue
        dst = os.path.join(data, rel, f)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(os.path.join(root, f), dst)
# Android builds of the engine assemblies replace the desktop ones.
am = os.path.join(unity, 'Variations', 'mono', 'Managed')
n = 0
for f in os.listdir(am):
    if f.endswith('.dll') and os.path.exists(os.path.join(data, 'Managed', f)):
        shutil.copy2(os.path.join(am, f), os.path.join(data, 'Managed', f)); n += 1
print('replaced', n, 'engine assemblies')
# Linux class libraries (mscorlib, System...) replace the Windows ones.
if classlibs:
    libs = {}
    for root, dirs, files in os.walk(classlibs):
        for f in files:
            if f.endswith('.dll'): libs.setdefault(f, os.path.join(root, f))
    n = 0
    for f in os.listdir(os.path.join(data, 'Managed')):
        if f in libs:
            shutil.copy2(libs[f], os.path.join(data, 'Managed', f)); n += 1
    print('replaced', n, 'class libraries from', classlibs)
elif os.path.exists(os.path.join(game, '..', 'UnityPlayer.dll')):
    print('warning: Windows build without CLASSLIBS: mscorlib will call Windows APIs')
# Mono's configuration where the Android player looks for it.
old_mono = os.path.join(game, 'Mono', 'etc', 'mono')
new_mono = os.path.join(os.path.dirname(os.path.abspath(game)), 'MonoBleedingEdge', 'etc')
if os.path.isdir(old_mono):   # Unity 2017: Managed/mono/2.0/machine.config
    os.makedirs(os.path.join(data, 'Managed', 'mono', '2.0'), exist_ok=True)
    shutil.copy2(os.path.join(old_mono, '2.0', 'machine.config'), os.path.join(data, 'Managed', 'mono', '2.0', 'machine.config'))
elif os.path.isdir(new_mono): # Unity 2018+: Managed/etc/mono/...
    shutil.copytree(new_mono, os.path.join(data, 'Managed', 'etc'), dirs_exist_ok=True)
else:
    print('warning: no Mono configuration found')
# The Android player's own built-in resources: it loads them from the Data folder itself (without them it can't even
# load its error shader and crashes). Unity 2017 also gets the same file in Resources/ in place of the desktop one;
# later players read only Data/, and the desktop copy in Resources/ is removed.
udr = os.path.join(unity, 'Data', 'unity default resources')
new_player = os.path.isdir(os.path.join(unity, 'Variations', 'mono', 'Release', 'MonoLibs'))
shutil.copy2(udr, os.path.join(data, 'unity default resources'))
if not new_player:
    shutil.copy2(udr, os.path.join(data, 'Resources', 'unity default resources'))
elif os.path.exists(os.path.join(data, 'Resources', 'unity default resources')):
    os.remove(os.path.join(data, 'Resources', 'unity default resources'))

# Retarget serialized files to Android (13).
# Format 9-21: 20-byte header, then the version string and an int32 target.
# Format 22+: 48-byte header (64-bit sizes), endianness byte at 40, then the version string.
def retarget(path):
    with open(path, 'r+b') as fh:
        h = fh.read(256)
        if len(h) < 64: return False
        ver = struct.unpack_from('>I', h, 8)[0]
        if 9 <= ver <= 21: little, start = h[16] == 0, 20
        elif 22 <= ver <= 30: little, start = h[40] == 0, 48
        else: return False
        if not (h[start:start + 1].isdigit()): return False
        off = h.index(b'\0', start) + 1
        fmt = '<i' if little else '>i'
        old = struct.unpack_from(fmt, h, off)[0]
        if old not in (2, 5, 13, 19, 24, 25, 27): return False   # Mac, Win32, Android, Win64, Linux64...
        if old == 13: return True
        fh.seek(off); fh.write(struct.pack(fmt, 13))
        print(f'  {os.path.relpath(path, data)}: v{ver} target {old} -> 13')
        return True
for root, dirs, files in os.walk(data):
    if os.path.relpath(root, data).split(os.sep)[0] in ('Managed', 'StreamingAssets'): continue
    for f in files:
        if f.endswith(('.resS', '.resource', '.json', '.config', '.info')) or f == 'unity default resources': continue
        retarget(os.path.join(root, f))
