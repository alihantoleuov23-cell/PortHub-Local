#!/bin/sh
# Builds PortHub's J2i.Net.XInputWrapper.dll (XboxController.cs) without any game or Unity files: Unity 5's engine
# is replaced by the reference stub in stubs/, and the framework by the .NET 2.0 assemblies Unity 5's Mono uses
# (same names, versions and keys; Windows keeps them in C:/Windows/Microsoft.NET/Framework/v2.0.50727).
# usage: build-dll-stubs.sh <dir with mscorlib.dll 2.0> <out.dll>
set -e
FW="$1"; OUT="$2"; HERE="$(cd "$(dirname "$0")" && pwd)"
CSC="$(ls -d "$(dirname "$(command -v dotnet)")"/sdk/*/Roslyn/bincore/csc.dll | tail -1)"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
cs() { dotnet "$CSC" -nologo -nostdlib -noconfig -optimize+ -langversion:7.3 -nowarn:1701,1702 -r:"$FW/mscorlib.dll" "$@"; }
cs -target:library -out:"$TMP/UnityEngine.dll" "$HERE/stubs/UnityEngine.cs"
cs -target:library -out:"$OUT" -r:"$TMP/UnityEngine.dll" "$HERE/XboxController.cs"
