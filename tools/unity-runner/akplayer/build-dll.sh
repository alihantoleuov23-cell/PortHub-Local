#!/bin/sh
# Builds PortHub.AkPlayer.dll against the game's own Managed folder (Unity 2017 Mono, .NET 3.5 profile).
# usage: build-dll.sh <EtG_Data/Managed> <out.dll>
set -e
M="$1"; OUT="$2"; HERE="$(cd "$(dirname "$0")" && pwd)"
CSC="$(ls -d "$(dirname "$(command -v dotnet)")"/sdk/*/Roslyn/bincore/csc.dll | tail -1)"
dotnet "$CSC" -nologo -nostdlib -noconfig -target:library -optimize+ -langversion:7.3 -nowarn:1701,1702 \
  -out:"$OUT" -r:"$M/mscorlib.dll" -r:"$M/System.dll" -r:"$M/System.Core.dll" \
  -r:"$M/UnityEngine.dll" -r:"$M/UnityEngine.CoreModule.dll" -r:"$M/UnityEngine.AudioModule.dll" \
  "$HERE"/src/*.cs "$HERE"/unity/*.cs
