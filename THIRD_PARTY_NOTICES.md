# Third-party notices

PortHub is licensed under the GNU General Public License v3.0 (see [LICENSE](LICENSE)). It includes or links the
following third-party software, each under its own licence. All of them are compatible with GPL-3.0.

## Libraries in the app

| Component | Licence | Source |
| --- | --- | --- |
| JavaSteam, JavaSteam DepotDownloader | MIT | https://github.com/Longi94/JavaSteam |
| Protocol Buffers (protobuf-java) | BSD-3-Clause | https://github.com/protocolbuffers/protobuf |
| Bouncy Castle (bcprov) | MIT (Bouncy Castle Licence) | https://www.bouncycastle.org |
| XZ for Java | 0BSD | https://tukaani.org/xz/java.html |
| zstd-jni | BSD-2-Clause | https://github.com/luben/zstd-jni |
| OkHttp | Apache-2.0 | https://github.com/square/okhttp |
| Kotlin coroutines, kotlinx.serialization | Apache-2.0 | https://github.com/Kotlin |
| AndroidX, Jetpack Compose | Apache-2.0 | https://developer.android.com/jetpack/androidx |
| ZXing core | Apache-2.0 | https://github.com/zxing/zxing |
| Coil | Apache-2.0 | https://github.com/coil-kt/coil |
| apksig | Apache-2.0 | https://android.googlesource.com/platform/tools/apksig |
| R8 | BSD-3-Clause | https://r8.googlesource.com/r8 |

## Native libraries in the app

| Library | Built from | Licence |
| --- | --- | --- |
| `libhactool.so` | hactool (`tools/build-hactool.sh`); full licence in `app/src/main/assets/hactool-LICENSE.txt` | ISC |
| `libshaderxlat.so` | `tools/unity-runner/shaderxlat` + Unity's HLSLcc (https://github.com/Unity-Technologies/HLSLcc) | MIT (HLSLcc) |
| `libporthub_macos.so` | `tools/macos-runner`; its shader translator uses dxil-spirv (https://github.com/HansKristian-Work/dxil-spirv) with the bc-decoder, glslang SPIR-V builder and SPIRV-Headers code it bundles | MIT (dxil-spirv, bc-decoder, SPIRV-Headers), BSD-3-Clause (glslang SPIR-V builder) |
| `libc++_shared.so` | The Android NDK's LLVM libc++, used by `libporthub_macos.so` | Apache-2.0 with LLVM exception |
| `libunityprep.so` | `tools/unity-runner/patcher`, compiled with .NET Native AOT; uses Mono.Cecil (https://github.com/jbevain/cecil) and K4os.Compression.LZ4 (https://github.com/MiloszKrajewski/K4os.Compression.LZ4) | MIT (.NET runtime, Mono.Cecil, K4os LZ4) |

## Other

- `tools/unity-runner/patcher/layouts-*.json` are Unity type layouts taken from UnityPy (https://github.com/K0lb3/UnityPy, MIT).
- The Gradle wrapper (`gradlew`, `gradle-wrapper.jar`) is Apache-2.0.
- Catalog data © OpenPortsGames contributors, CC BY 4.0 (https://openportsgames.com), loaded at runtime.
- Console covers are loaded at runtime from libretro-thumbnails and the Nintendo eShop CDN; none are bundled.

PortHub contains no game code or game data. Ports it installs are separate apps under their own licences. PortHub
forks keep their upstream licences, and so do runners that PortHub downloads to the device (such as Unity's Android
player).
