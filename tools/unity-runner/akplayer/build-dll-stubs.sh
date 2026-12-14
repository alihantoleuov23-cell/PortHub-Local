#!/bin/sh
# Builds PortHub.AkPlayer.dll without any game or Unity files: Unity's engine is replaced by PortHub's reference stubs
# (stubs/), and the framework by .NET Framework 2.0/3.5 reference assemblies (same names, versions and keys as the
# Mono profile Unity 2017 games use). This is the build PortHub ships.
# usage: build-dll-stubs.sh <dir with mscorlib.dll, System.dll, System.Core.dll> <out.dll>
#   e.g. the "build/.NETFramework/v3.5" folder of the Microsoft.NETFramework.ReferenceAssemblies.net35 NuGet package
set -e
FW="$1"; OUT="$2"; HERE="$(cd "$(dirname "$0")" && pwd)"
CSC="$(ls -d "$(dirname "$(command -v dotnet)")"/sdk/*/Roslyn/bincore/csc.dll | tail -1)"
TMP="$(dirname "$OUT")/stubs"; mkdir -p "$TMP"
cs() { dotnet "$CSC" -nologo -nostdlib -noconfig -optimize+ -langversion:7.3 -nowarn:1701,1702,660,661 -r:"$FW/mscorlib.dll" "$@"; }
cs -target:library -out:"$TMP/UnityEngine.CoreModule.dll" "$HERE/stubs/CoreModule.cs"
cs -target:library -out:"$TMP/UnityEngine.AudioModule.dll" -r:"$TMP/UnityEngine.CoreModule.dll" "$HERE/stubs/AudioModule.cs"
cs -target:library -out:"$OUT" -r:"$FW/System.dll" -r:"$FW/System.Core.dll" \
  -r:"$TMP/UnityEngine.CoreModule.dll" -r:"$TMP/UnityEngine.AudioModule.dll" \
  "$HERE"/src/*.cs "$HERE"/unity/*.cs
