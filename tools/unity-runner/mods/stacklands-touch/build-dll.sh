#!/bin/sh
# Builds PortHub.StacklandsTouch.dll against the game's own Managed folder (for checking the stub build: both must
# reference the same members).
# usage: build-dll.sh <Stacklands_Data/Managed> <out.dll>
set -e
M="$1"; OUT="$2"; HERE="$(cd "$(dirname "$0")" && pwd)"
CSC="$(ls -d "$(dirname "$(command -v dotnet)")"/sdk/*/Roslyn/bincore/csc.dll | tail -1)"
dotnet "$CSC" -nologo -nostdlib -noconfig -target:library -optimize+ -langversion:7.3 -nowarn:1701,1702 \
  -out:"$OUT" -r:"$M/mscorlib.dll" -r:"$M/netstandard.dll" -r:"$M/System.dll" -r:"$M/System.Core.dll" \
  -r:"$M/UnityEngine.CoreModule.dll" -r:"$M/UnityEngine.UI.dll" -r:"$M/GameScripts.dll" \
  "$HERE"/*.cs
