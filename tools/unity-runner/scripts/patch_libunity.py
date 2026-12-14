"""Patch Unity 2017.4.27f1's Android Mono player engine (libunity.so, armeabi-v7a, Release) so it can run a Linux
build of a game. Every patch replaces one ARM instruction; the original word is checked first, so the script refuses
any other libunity build. In this file, file offset == virtual address for all patched sites (first load segment).

usage: patch_libunity.py IN OUT
"""
import struct, sys

NOP = 0xE320F000
PATCHES = [
    # --- Renderer: always create the Vulkan device (21). InitializeGfxDevice loads the requested renderer from
    # player settings at three sites; each becomes `mov r0,#21`.
    (0x4F9B5C, 0xE79F0002, 0xE3A00015, "Vulkan renderer"),
    (0x4F9B8C, 0xE79F0000, 0xE3A00015, "Vulkan renderer"),
    (0x4F9E90, 0xE79F0000, 0xE3A00015, "Vulkan renderer"),
    # --- Render thread: g_ForcedGfxThreadingMode read becomes `mov r5,#2` (threaded). Without a render thread,
    # texture uploads from asset bundles never complete during a synchronous scene load.
    (0x4F9A68, 0xE79F5000, 0xE3A05002, "threaded rendering"),
    # --- Accept serialized files and asset bundles built for another platform (Linux = 25). SerializedFile::
    # ReadMetadata<false/true> load the file's build target (`ldr r2,[sp,#0xe8]`); it becomes `mov r2,#13` (Android).
    (0x88B1A4, 0xE59D20E8, 0xE3A0200D, "accept Linux build target"),
    (0x88BF34, 0xE59D20E8, 0xE3A0200D, "accept Linux build target"),
    # --- TimeSliceAwakeFromLoadQueue::IntegrateTimeSliced waits for AsyncUploadManager::HasCompleted(fence) before
    # integrating a loaded object; the wait never ends during level loads here. `bl HasCompleted` becomes
    # `mov r0,#1`; Texture2D::AwakeFromLoad then forces a synchronous upload, so textures still arrive.
    (0x86B878, 0xEBF559CA, 0xE3A00001, "skip async upload fence wait"),
    # --- InputInit also maps some gamepad keycodes to keyboard keys (L1/R1 -> Shift, L2/R2 -> Alt,
    # Start -> Return, Select -> Pause), so games think a keyboard is in use. Drop those table entries;
    # the buttons still arrive as joystick buttons.
    (0x2DF1FC, 0xE5840198, NOP, "gamepad L1 not a keyboard key"),
    (0x2DF204, 0xE584019C, NOP, "gamepad R1 not a keyboard key"),
    (0x2DF20C, 0xE58401A0, NOP, "gamepad L2 not a keyboard key"),
    (0x2DF214, 0xE58401A4, NOP, "gamepad R2 not a keyboard key"),
    (0x2DF21C, 0xE58401B0, NOP, "gamepad Start not a keyboard key"),
    (0x2DF224, 0xE58401B4, NOP, "gamepad Select not a keyboard key"),
]

def main(src, dst):
    d = bytearray(open(src, "rb").read())
    for va, orig, new, what in PATCHES:
        cur = struct.unpack_from("<I", d, va)[0]
        if cur == new:
            continue
        if cur != orig:
            raise SystemExit(f"{va:#x} ({what}): found {cur:#010x}, expected {orig:#010x}: not the analysed libunity")
        struct.pack_into("<I", d, va, new)
    open(dst, "wb").write(d)
    print(f"patched {len(PATCHES)} sites -> {dst}")

if __name__ == "__main__":
    main(*sys.argv[1:3])
