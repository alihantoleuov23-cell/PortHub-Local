#!/bin/sh
# Builds PortHub's macOS runner: libporthub_macos.so, a NativeActivity library that loads a game's arm64 macOS
# executable (and its own FMOD / Bink dylibs) and runs it on Android stand-ins for libSystem, the Objective-C
# runtime, Foundation/AppKit, SDL2's controller API, CoreAudio and Metal (on Vulkan, shaders via air2spv).
#   NDK=<android-ndk-r27c>  DXIL_SPIRV=<dxil-spirv checkout, see README.md>  ./build.sh
# Output: out/libporthub_macos.so, copied with the NDK's libc++_shared.so into PortHub's jniLibs.
set -e
cd "$(dirname "$0")"
: "${NDK:?set NDK to the Android NDK (r27c)}"; : "${DXIL_SPIRV:?set DXIL_SPIRV to a dxil-spirv checkout (README.md)}"
case "$(uname -s)" in MINGW*|MSYS*) HOST=windows-x86_64; EXE=.exe;; Darwin) HOST=darwin-x86_64; EXE=;; *) HOST=linux-x86_64; EXE=;; esac
BIN=$NDK/toolchains/llvm/prebuilt/$HOST/bin
TGT="--target=aarch64-linux-android30"
CC="$BIN/clang$EXE $TGT"; CXX="$BIN/clang++$EXE $TGT"
OUT=${BUILD:-out}; mkdir -p $OUT   # BUILD=<short path> on Windows (CMake trips over long paths)
GLUE=$NDK/sources/android/native_app_glue

# air2spv (AIR -> SPIR-V) and the parts of dxil-spirv it uses
if [ ! -f $OUT/air/libair2spv.a ] || [ air2spv/air_converter.cpp -nt $OUT/air/libair2spv.a ]; then
  mkdir -p $OUT/air-src && cp air2spv/* $OUT/air-src/   # built from a copy: the build folder may be a short path
  cmake -S $OUT/air-src -B $OUT/air -G Ninja -DCMAKE_BUILD_TYPE=Release -DDXIL_SPIRV="$DXIL_SPIRV" \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=30
  cmake --build $OUT/air --target air2spv
fi

CF="-O2 -g -fPIC -Wall -Wno-unused-function -Wno-misleading-indentation"
for f in imports dsys objc found sdl dylib coreaudio; do $CC $CF -c src/$f.c -o $OUT/$f.o; done
$CC $CF -Dmain=m0_main -c src/loader.c -o $OUT/loader.o
$CXX -O2 -g -fPIC -std=c++17 -Wall -Wno-unused-function -Wno-unused-variable -Wno-missing-field-initializers -c src/mtl.cpp -o $OUT/mtl.o
$CC -c src/thunks.S -o $OUT/thunks.o
$CC -O2 -g -fPIC -I"$GLUE" -c "$GLUE/android_native_app_glue.c" -o $OUT/glue.o
$CC $CF -I"$GLUE" -c src/host.c -o $OUT/host.o
$CXX -shared -fuse-ld=lld -Wl,-soname,libporthub_macos.so -Wl,-u,ANativeActivity_onCreate -o $OUT/libporthub_macos.debug.so \
  $OUT/host.o $OUT/glue.o $OUT/loader.o $OUT/imports.o $OUT/dsys.o $OUT/objc.o $OUT/found.o $OUT/sdl.o $OUT/dylib.o \
  $OUT/coreaudio.o $OUT/mtl.o $OUT/thunks.o $OUT/air/libair2spv.a $OUT/air/libdxspv.a \
  -landroid -laaudio -lvulkan -lm -ldl -llog -static-libstdc++
"$BIN/llvm-strip$EXE" -o $OUT/libporthub_macos.so $OUT/libporthub_macos.debug.so
# The game's own libc++ imports are bound to the NDK's libc++_shared.so (loaded by name at run time).
J=../../app/src/main/jniLibs/arm64-v8a
cp $OUT/libporthub_macos.so $J/
cp "$NDK/toolchains/llvm/prebuilt/$HOST/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" $J/
ls -la $J/libporthub_macos.so $J/libc++_shared.so
