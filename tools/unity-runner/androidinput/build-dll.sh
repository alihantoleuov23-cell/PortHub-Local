#!/bin/sh
# Builds PortHub.AndroidInput.dll against the game's own Managed folder (Unity 2019+ Mono with the Input System package).
# usage: build-dll.sh <Game_Data/Managed> <out.dll>
set -e
M="$1"; OUT="$2"; HERE="$(cd "$(dirname "$0")" && pwd)"
CSC="$(ls -d "$(dirname "$(command -v dotnet)")"/sdk/*/Roslyn/bincore/csc.dll | tail -1)"
dotnet "$CSC" -nologo -nostdlib -noconfig -target:library -optimize+ -langversion:7.3 -nowarn:1701,1702 \
  -out:"$OUT" -r:"$M/mscorlib.dll" -r:"$M/netstandard.dll" -r:"$M/System.dll" -r:"$M/System.Core.dll" \
  -r:"$M/UnityEngine.CoreModule.dll" -r:"$M/Unity.InputSystem.dll" \
  "$HERE"/*.cs
