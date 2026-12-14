#!/bin/sh
# Builds PortHub.StacklandsTouch.dll without any game or Unity files: GameScripts, UnityEngine.CoreModule and
# UnityEngine.UI are replaced by reference stubs (stubs/), the framework by .NET Framework 4.x reference assemblies
# (same names, versions and keys as Unity's Mono profile). This is the build PortHub ships, with manifest.json, in
# app/src/main/assets/unity/mods/porthub_touch.
# usage: build-dll-stubs.sh <dir with mscorlib.dll> <out.dll>
#   e.g. "C:/Program Files (x86)/Reference Assemblies/Microsoft/Framework/.NETFramework/v4.7.1"
set -e
FW="$1"; OUT="$2"; HERE="$(cd "$(dirname "$0")" && pwd)"
CSC="$(ls -d "$(dirname "$(command -v dotnet)")"/sdk/*/Roslyn/bincore/csc.dll | tail -1)"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
cs() { dotnet "$CSC" -nologo -nostdlib -noconfig -optimize+ -langversion:7.3 -nowarn:1701,1702,0067 -r:"$FW/mscorlib.dll" "$@"; }
cs -target:library -out:"$TMP/UnityEngine.CoreModule.dll" "$HERE/stubs/CoreModule.cs"
cs -target:library -out:"$TMP/UnityEngine.UI.dll" -r:"$TMP/UnityEngine.CoreModule.dll" "$HERE/stubs/UI.cs"
cs -target:library -out:"$TMP/GameScripts.dll" -r:"$TMP/UnityEngine.CoreModule.dll" -r:"$TMP/UnityEngine.UI.dll" "$HERE/stubs/GameScripts.cs"
cs -target:library -out:"$OUT" -r:"$TMP/UnityEngine.CoreModule.dll" -r:"$TMP/UnityEngine.UI.dll" -r:"$TMP/GameScripts.dll" \
  "$HERE"/*.cs
