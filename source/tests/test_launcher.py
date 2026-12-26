#!/usr/bin/env python3
"""Runs PlayWizard101.exe under Wine against tests/patch_server.py.

  xvfb-run python3 tests/test_launcher.py          needs wine (64-bit) and gcc-mingw-w64-x86-64; WINE=... to choose one
"""
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import patch_server

ROOT = Path(__file__).resolve().parent.parent
WINE = os.environ.get("WINE") or shutil.which("wine64") or "/usr/lib/wine/wine64"
work = Path(tempfile.mkdtemp(prefix="w101-"))
env = {**{k: os.environ[k] for k in ("PATH", "HOME", "DISPLAY", "XAUTHORITY") if k in os.environ}, "WINEDEBUG": "-all", "WINEPREFIX": os.environ.get("WINEPREFIX", str(work / "prefix")),
       "WINEDLLOVERRIDES": "mscoree,mshtml="}
failed = 0


def need(ok, what):
    global failed
    print(("ok    " if ok else "FAIL  ") + what, flush=True)
    failed += not ok


subprocess.run([ROOT / "launcher/build.sh"], check=True)
subprocess.run(["x86_64-w64-mingw32-gcc", "-O2", "-s", "-o", work / "client.exe", ROOT / "tests/fake_client.c"], check=True)
client = (work / "client.exe").read_bytes()
rnd = random.Random(1)
blob = rnd.randbytes

server = patch_server.Server()
exe = work / "PlayWizard101.exe"
shutil.copy(ROOT / "launcher/PlayWizard101.exe", exe)
game = work / "Wizard101"


def run(*args, launch=False):
    server.requests.clear()
    r = subprocess.run([WINE, str(exe), "--patch-server", server.address, *([] if launch else ["--no-launch"]), *args],
                       env=env, cwd="/", capture_output=True, timeout=60)
    return r.returncode, {s for s, _, _ in server.requests}


def read(path):
    try:
        return (game / path).read_bytes()
    except FileNotFoundError:
        return None


root, zone, zone_dynamic = blob(3_000_000), blob(700_001), blob(900_000)
server.tables = {
    "Base": [("Bin/WizardGraphicalClient.exe", "", 4, client),
             ("Data/GameData/Root.wad", "", 1, root),
             ("Win/Names & 100%.xml", "Data/Names & 100%.xml", 1, b"<a/>"),
             ("Data/empty.txt", "", 1, b"")],
    "WizardCity-WC_Hub": [("Data/GameData/WizardCity-WC_Hub.wad", "", 1, zone), ("Data/GameData/Hub-Dynamic.wad", "", 5, zone_dynamic)],
    "PatchClient": [("PatchClient/BankA/WizardLauncher.exe", "", 1, b"not wanted")],
}

server.faults = {"Data/GameData/Root.wad": ["cut", "corrupt"], "Bin/WizardGraphicalClient.exe": ["404"]}
code, asked = run()
need(code == 0 and read("Bin/WizardGraphicalClient.exe") == client and read("Data/GameData/Root.wad") == root, "a first run installs the base game")
need(any(s == "Data/GameData/Root.wad" and span and span != "bytes=0-" for s, span, _ in server.requests), "a cut download carries on where it stopped")
need(read("Data/Names & 100%.xml") == b"<a/>" and read("Data/empty.txt") == b"", "odd names, other targets and empty files")
need(read("Data/GameData/WizardCity-WC_Hub.wad") is None and not (game / "PatchClient").exists(), "zones and KingsIsle's launcher are left out")
need(not list(game.rglob("*.part")), "no partial files stay behind")
need({ua for _, _, ua in server.requests} == {"KingsIsle Patcher"}, "requests name the patcher")
body, now = server.accepts[0]
need(body == bytes([1, 5, 0, 0]) + bytes(6) + now.to_bytes(4, "little") + (567).to_bytes(4, "little") + b"\x34\x12\x01" + bytes(6), "the handshake answers the server's offer")

need(run() == (0, set()), "a second run asks for the version and nothing else")

root2 = blob(2_000_000)
server.version, server.tables["Base"][1] = "V_r2", ("Data/GameData/Root.wad", "", 1, root2)
with open(game / "LocalPackagesList.txt", "w") as f:
    f.write("WizardCity-WC_Hub\r\n")  # as if the client had fetched a zone
code, asked = run()
need(code == 0 and asked == {"LatestFileList.bin", "Data/GameData/Root.wad", "Data/GameData/WizardCity-WC_Hub.wad"}, "an update fetches only what changed, zones included")
need(read("Data/GameData/Root.wad") == root2, "and replaces the old file")

(game / "Data/GameData/Root.wad").write_bytes(b"x" + root2[1:])
need(run()[1] == set(), "damage of the same size is not noticed on a normal run")
need(run("--check") == (0, {"LatestFileList.bin", "Data/GameData/Root.wad"}) and read("Data/GameData/Root.wad") == root2, "Check files finds and repairs it")

(game / "Data/GameData/Hub-Dynamic.wad").write_bytes(b"part of it")
need(run("--full")[0] == 0 and read("Data/GameData/Hub-Dynamic.wad") == zone_dynamic, "every zone at once includes the piecemeal ones")
server.version = "V_r3"
server.tables["Krok"] = [("Data/GameData/Krok.wad", "", 1, zone)]
need(run()[0] == 0 and read("Data/GameData/Krok.wad") == zone, "and that choice is kept for later updates")
need(read("LocalPackagesList.txt").split() == [b"WizardCity-WC_Hub", b"Krok"], "the client is told which zones it has")

server.version, server.chunked = "V_r4", True
server.tables["Base"][1] = ("Data/GameData/Root.wad", "", 1, root)
need(run()[0] == 0 and read("Data/GameData/Root.wad") == root, "chunked downloads")
server.chunked = False

server.version = "V_r5"
server.tables["Base"][1] = ("Data/GameData/Root.wad", "", 1, root2)
server.faults = {"Data/GameData/Root.wad": ["404"] * 9}
need(run()[0] == 1 and read("Data/GameData/Root.wad") == root, "a failed update leaves the old file whole")
server.faults = {}
need(run() == (0, {"LatestFileList.bin", "Data/GameData/Root.wad"}), "and the next run finishes it")

for evil in ("../evil.txt", "/evil.txt", "C:/evil.txt", "Data/../../evil.txt", "a\\..\\..\\evil.txt"):
    server.version += "x"
    server.tables["Bad"] = [("Data/evil", evil, 1, b"evil")]
    need(run()[0] == 1 and not list(work.glob("evil*")), f"a target outside the game folder is refused: {evil}")
del server.tables["Bad"]
good = patch_server.file_list(server.tables)
for name, raw in {"cut short": good[:-5], "a web page": b"<html>" * 50}.items():
    server.version, server.raw_list = server.version + "y", raw
    need(run()[0] == 1, f"a list that is {name} is refused")
server.raw_list = None

code, _ = run(launch=True)
started = (game / "Bin/started.txt").read_text().splitlines()
need("covered" not in started, "the launcher's window is gone before the game starts")
need(code == 0 and started[0].endswith("\\Wizard101\\Bin") and started[1].endswith('.exe" -L login.us.wizard101.com 12000'), "then the game starts, with its login server")
(game / "Bin/started.txt").unlink()
run("-L", "example.org", "1", launch=True)
need((game / "Bin/started.txt").read_text().splitlines()[1].endswith('.exe" -L example.org 1'), "launch arguments from Madeira go through")

(game / "Bin/fail").touch()
(game / "Bin/started.txt").unlink()
again = subprocess.Popen([WINE, str(exe), "--patch-server", server.address], env=env, cwd="/", stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
shown = False
for _ in range(20):
    time.sleep(1)
    if subprocess.run([WINE, str(work / "client.exe"), "look"], env=env, cwd="/", capture_output=True, timeout=60).returncode == 0:
        shown = True
        break
need(shown and (game / "Bin/started.txt").exists(), "a game that closes at once brings the launcher's window back")
again.kill()
again.wait()
(game / "Bin/fail").unlink()

address, server.address = server.address, "127.0.0.1:9"
need(run()[0] == 0, "with the update server down, an installed game still starts")
shutil.rmtree(game)
need(run()[0] == 1, "and a first install says so")

# Steam's copy: Valve's client starts our launcher under the name of KingsIsle's, inside the game's folder.
server.address, server.version = address, "V_s1"
game = work / "Steam" / "Wizard101"
(game / "Bin").mkdir(parents=True)
(game / "Data/GameData").mkdir(parents=True)
exe = game / "Wizard101.exe"
shutil.copy(ROOT / "launcher/PlayWizard101.exe", exe)
(game / "Bin/WizardGraphicalClient.exe").write_bytes(client)
(game / "Bin/steam_api64.dll").write_bytes(b"MZ")
(game / "Data/GameData/Root.wad").write_bytes(root2)
(game / "Data/GameData/WizardCity-WC_Hub.wad").write_bytes(b"old" + zone[3:])
server.tables["Base"].append(("Wizard101.exe", "", 1, b"KingsIsle's launcher"))
code, asked = run("-from", "steam", launch=True)
need(code == 0 and asked == {"LatestFileList.bin", "Win/Names & 100%.xml", "Data/empty.txt", "Data/GameData/WizardCity-WC_Hub.wad"},
     "Steam: its files are used and brought up to date, zones without a list included")
need(read("Wizard101.exe") == (ROOT / "launcher/PlayWizard101.exe").read_bytes(), "Steam: the launcher does not replace itself")
started = (game / "Bin/started.txt").read_text().splitlines()
need(started[1].endswith('.exe" -L login.us.wizard101.com 12000 -A en-US -ST -P 0 -PT 0') and started[2:] == ["SteamAppId 799960"], "Steam: the client starts as the Steam version")
need(run() == (0, set()), "Steam: a second run asks for the version and nothing else")
(game / "PatchClient/BankA").mkdir(parents=True)
shutil.move(exe, game / "PatchClient/BankA/Launcher.exe")
exe = game / "PatchClient/BankA/Launcher.exe"
need(run() == (0, set()), "Steam: it finds the game from a folder below, too")
subprocess.run([WINE, str(exe), "--no-launch"], env=env, cwd="/", capture_output=True, timeout=60)
need("patch server patch.us.wizard101.com:12700" in (work / "Steam/Wizard101-launcher.log").read_text(), "Steam: updates come from KingsIsle's Steam server")

shutil.rmtree(work, ignore_errors=True)
sys.exit(1 if failed else 0)
