# Generates src/bridge_names.inc and src/bridge_fwd.inc from the Unity versions' il2cpp API lists (api-<version>.txt):
# every il2cpp_* export libunity looks up; the ones bridge.c doesn't define itself are forwarded to GameAssembly.
# Several lists make one loader for all those versions (a name the game's GameAssembly lacks is never called by its
# libunity; the loader logs it at start).
import re, sys, os
os.chdir(os.path.dirname(os.path.abspath(__file__)))
lists = sys.argv[1:] or ['api-2020.3.txt', 'api-2023.2.txt']
names = sorted(set(n for l in lists for n in open(l).read().split()))
src = open('src/bridge.c').read() + open('src/gamepad.inc').read()
special = set(re.findall(r'EXPORT \w[\w\s\*]*?\b(il2cpp_\w+)\(', src)) | set(re.findall(r'^CB1\((il2cpp_\w+)', src, re.M))
boolret = set('''class_has_attribute class_has_parent class_has_references class_is_abstract class_is_assignable_from class_is_blittable
class_is_enum class_is_generic class_is_inflated class_is_interface class_is_subclass_of class_is_valuetype custom_attrs_has_attr
field_has_attribute field_is_literal gc_has_strict_wbarriers gc_is_disabled gc_is_incremental is_debugger_attached is_vm_thread
method_has_attribute method_is_generic method_is_inflated method_is_instance monitor_try_enter monitor_try_wait string_is_interned
type_equals type_is_byref type_is_pointer_type type_is_static thread_get_frame_at thread_get_top_frame current_thread_get_top_frame
current_thread_get_frame_at'''.split())
api = sorted(set(names) | special | {'il2cpp_gc_is_incremental'})
with open('src/bridge_names.inc', 'w') as f:
    f.write('enum {\n' + ''.join(f'    I_{n},\n' for n in api) + '    NAPI\n};\n')
    f.write('static const char* ga_names[NAPI] = {\n' + ''.join(f'    "{n}",\n' for n in api) + '};\n')
with open('src/bridge_fwd.inc', 'w') as f:
    for n in api:
        if n in special or n not in names: continue
        if n[7:] in boolret: f.write(f'EXPORT u64 {n}(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h) {{ return fwd(I_{n}, a, b, c, d, e, f, g, h) & 0xFF; }}\n')
        elif n.startswith('il2cpp_method_'):
            # libunity looks up Android-only engine methods the Windows build stripped (AudioSettings.Mobile callbacks)
            # and calls getters on the NULL result: answer 0 instead of crashing in the translated runtime
            f.write(f'EXPORT u64 {n}(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h) {{ if (!a) return 0; return fwd(I_{n}, a, b, c, d, e, f, g, h); }}\n')
        else: f.write(f'FWD({n})\n')
print(len(api), 'names,', len(special), 'special:', ' '.join(sorted(special)))
missing = [n for n in names if n not in api]
