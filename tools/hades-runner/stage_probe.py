"""Stage an owned Steam installation in the debug APK's private files directory."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tarfile
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("serial")
parser.add_argument("game", type=Path)
parser.add_argument("build", type=Path)
parser.add_argument("--no-video", action="store_true", help="Diagnose startup without Bink animation")
parser.add_argument("--fmod", type=Path, help="Directory with the two pinned arm64 FMOD libraries")
args = parser.parse_args()
package = "dev.porthub.hadesprobe"
adb = ["adb", "-s", args.serial, "shell"]
root = args.game
inputs = {
    "Hades.exe": root / "x64Vk/Hades.exe",
    "EngineWin64sv.dll": root / "x64Vk/EngineWin64sv.dll",
}
if args.fmod:
    recipe = json.loads(Path(__file__).with_name("recipe.json").read_text())["recipes"][0]
    for entry, sha in recipe["hadesAudio"]["files"].items():
        file = args.fmod / Path(entry).name
        if not file.is_file() or hashlib.sha256(file.read_bytes()).hexdigest() != sha:
            parser.error(f"Missing or incorrect Android FMOD library: {file}")
        inputs["fmod/" + file.name] = file
if not args.no_video:
    inputs["bink2w64.dll"] = root / "x64Vk/bink2w64.dll"
for folder in ["Audio/FMOD/Build", "Scripts", "Game", "Maps", "Subtitles", "Win/Fonts/en", "Win/Maps",
               "Movies/720p", "Win/Packages/720p", "Win/EffectsForgeVulkan"]:
    inputs["Content/" + folder] = root / "Content" / folder
for path in inputs.values():
    if not path.exists():
        parser.error(f"Missing {path}")

subprocess.run(adb + ["am", "force-stop", package], check=True)
subprocess.run(adb + ["run-as", package, "mkdir", "-p", "files"], check=True)
if args.no_video:
    subprocess.run(adb + ["run-as", package, "rm", "-f", "files/bink2w64.dll"], check=True)
if not args.fmod:
    subprocess.run(adb + ["run-as", package, "rm", "-f", "files/fmod/libfmod.so",
                          "files/fmod/libfmodstudio.so"], check=True)
with tempfile.TemporaryDirectory(dir=args.build) as scratch:
    remote = "/data/local/tmp/porthub-hades-" + Path(scratch).name
    subprocess.run(adb + ["mkdir", "-m", "700", remote], check=True)
    try:
        for name, path in inputs.items():
            local = Path(scratch) / "part.tar"
            with tarfile.open(local, "w", format=tarfile.GNU_FORMAT) as archive:
                archive.add(path, arcname=name)
            subprocess.run(adb[:-1] + ["push", "-Z", str(local), remote + "/part.tar"], check=True)
            subprocess.run(adb + [f"run-as {package} tar -xf - -C files < {remote}/part.tar"], check=True)
    finally:
        subprocess.run(adb + ["rm", "-f", remote + "/part.tar"], check=True)
        subprocess.run(adb + ["rmdir", remote], check=True)
