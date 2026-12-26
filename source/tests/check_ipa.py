#!/usr/bin/env python3
"""Checks Wizard101.ipa against the Madeira IPA it was made from.

  python3 tests/check_ipa.py Madeira-0.3.6.ipa Wizard101.ipa <Madeira checkout>       needs clang

The library that sets the app up is C with no iOS-only calls, so the same source is also built for this
computer and run on made-up app folders.
"""
import json
import os
import plistlib
import re
import struct
import subprocess
import sys
import tempfile
import urllib.parse
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "ios"))
import build_ipa  # noqa: E402

failed = 0


def need(ok, what):
    global failed
    print(("ok    " if ok else "FAIL  ") + what)
    failed += not ok


def commands(data):
    count, at, out = struct.unpack_from("<I", data, 16)[0], 32, []
    for _ in range(count):
        length = struct.unpack_from("<I", data, at + 4)[0]
        out.append(data[at:at + length])
        at += length
    return out, at


source, result = zipfile.ZipFile(sys.argv[1]), zipfile.ZipFile(sys.argv[2])
library_swift = (Path(sys.argv[3]) / "app/Madeira/Library.swift").read_text(encoding="utf-8")
APP = build_ipa.APP
old = {i.filename: (i.CRC, i.external_attr >> 16) for i in source.infolist() if not i.is_dir()}
new = {i.filename: (i.CRC, i.external_attr >> 16) for i in result.infolist() if not i.is_dir()}
changed = {n for n in old if new.get(n, (0,))[0] != old[n][0]}
icons = {APP + p.name for p in (ROOT / "ios/icon").glob("AppIcon*.png")}
extensions = {n for n in old if re.search(r"\.appex/Info\.plist$", n)}
need(changed == {APP + "Madeira", APP + "Info.plist"} | icons | extensions and len(icons) == 4 and extensions, "only the program, the Info.plists and the icons differ")
need({n[len(APP):] for n in new.keys() - old.keys()} == {"Frameworks/Wizard101Setup.dylib", "Wizard101/PlayWizard101.exe", "Wizard101/entry.json",
     "Wizard101/game.cfg", "Wizard101/madeira.cfg", "Wizard101/input.json", "Wizard101/NOTICE.txt"}, "only our files are added")
need(new[APP + "Madeira"][1] & 0o111 == 0o111, "the app can be run")

before, after = source.read(APP + "Madeira"), result.read(APP + "Madeira")
(a, _), (b, end) = commands(before), commands(after)
sites = [at - build_ipa.BASE for at in build_ipa.LINK_USES.values()]
unlinked = bytearray(after)  # as it was before the links' name was changed in the code
for at in sites:
    unlinked[at:at + 8] = before[at:at + 8]
need(b[:-1] == a and b"@rpath/Wizard101Setup.dylib\0" in b[-1] and len(before) == len(after)
     and unlinked[end:] == before[end:].replace(b"localdevvpn://enable?scheme=madeira\0", b"localdevvpn://enable?scheme=wizplay\0"),
     "the app loads our library too; in its code only the name of its links differs")
info, was = plistlib.loads(result.read(APP + "Info.plist")), plistlib.loads(source.read(APP + "Info.plist"))
need({k for k in was if info.get(k) != was[k]} == {"CFBundleShortVersionString", "CFBundleDisplayName", "CFBundleName", "CFBundleIdentifier", "CFBundleURLTypes", "CFBundleDocumentTypes",
     "UTExportedTypeDeclarations", "BGTaskSchedulerPermittedIdentifiers", "MadeiraGetHelpKey"} and "MadeiraGetHelpKey" not in info, "Info.plist: its own name, version, identifier and link, and no reports to Madeira's team")
every = [info] + [plistlib.loads(result.read(n)) for n in extensions]
shortcuts = (Path(sys.argv[3]) / "app/Madeira/SavesAndShortcuts.swift").read_text(encoding="utf-8")
need('url.host?.lowercased() == "play"' in shortcuts and '$0.name == "exe"' in shortcuts, "Madeira still opens a game from a link")
need(b"madeora" not in b"".join(plistlib.dumps(i) for i in every) and all(i["CFBundleIdentifier"].startswith(info["CFBundleIdentifier"]) for i in every)
     and info["CFBundleURLTypes"][0]["CFBundleURLSchemes"] == ["wizplay"], "nothing is shared with an installed Madeira")

with tempfile.TemporaryDirectory() as work:
    program = Path(work) / "Madeira"
    program.write_bytes(after)
    symbols = {l.split()[-1]: int(l.split()[0], 16) for l in subprocess.run(["llvm-nm", program], capture_output=True, text=True, check=True).stdout.splitlines() if len(l.split()) == 3}
    ends = sorted(symbols.values())
    good = True
    for symbol, at in build_ipa.LINK_USES.items():
        code = subprocess.run(["llvm-objdump", "-d", "--no-show-raw-insn", f"--start-address={at}", f"--stop-address={at + 12}", program], capture_output=True, text=True, check=True).stdout
        page, low, length = re.search(r"adrp\s+x0, 0x(\w+).*\n.*add\s+x0, x0, #0x(\w+)\n.*mov\s+w8, #0x(\w+)", code).groups()
        name = int(page, 16) + int(low, 16) - build_ipa.BASE
        good &= after[name:name + int(length, 16)] == b"wizplay" and symbols[symbol] < at < min(e for e in ends if e > symbols[symbol])
    need(good, "Madeira's code takes and makes links with this app's name")

swift = "".join(p.read_text(encoding="utf-8") for p in (Path(sys.argv[3]) / "app/Madeira").glob("*.swift") if "generated" not in p.name)
unknown = [n for n in re.findall(r"env\.(\w+) = 0", build_ipa.SETTINGS) if f'lag("{n}"' not in swift]
need(not unknown, "Madeira still has every switch we turn off " + " ".join(unknown))
start = (Path(sys.argv[3]) / "app/Madeira/DockStartProgram.swift").read_text(encoding="utf-8")
need('key = "MadeiraDockStartProgram"' in start, "Madeira still keeps the Steam start choice under that name")
entry = json.loads(result.read(APP + "Wizard101/entry.json"))
fields = re.search(r"^struct LibraryEntry.*?^\}$", library_swift, re.S | re.M).group(0)
stored = [(m[1], m[2]) for m in re.finditer(r"^    var (\w+)([^{\n]*)$", fields, re.M)]
required = {name for name, rest in stored if not rest.split("=")[0].split("//")[0].strip().endswith("?")}
need(required <= set(entry), "the game has every field Madeira requires: " + " ".join(sorted(required)))
need(set(entry) <= {name for name, _ in stored}, "and no unknown ones")
need((entry["steamAppID"], entry["relativePath"], entry["arguments"]) == (799960, build_ipa.GAME_FOLDER, "") and result.read(APP + "Wizard101/PlayWizard101.exe")[:2] == b"MZ", "it is Steam's Wizard101, and the launcher is inside")

with tempfile.TemporaryDirectory() as work:
    work = Path(work)
    app = work / "bundle/Payload/Madeira.app"
    (app / "Frameworks").mkdir(parents=True)
    for n in new:
        if n.startswith(APP + "Wizard101/"):
            result.extract(n, work / "bundle")
    lib = app / "Frameworks/Wizard101Setup.dylib"
    name = build_ipa.config_name(build_ipa.WINDOWS_FOLDER)
    subprocess.run(["clang", "-shared", "-fPIC", "-g", "-fsanitize=undefined", "-fsanitize-trap=undefined", "-fno-sanitize=function", f'-DCONFIG_NAME="{name}"',
                    f'-DGAME_FOLDER="{build_ipa.GAME_FOLDER}"', f'-DSTART_LINK="{build_ipa.start_link()}"', ROOT / "tests/fake_cf.c",
                    "-Wno-incompatible-library-redeclaration", ROOT / "ios/setup.c", "-o", lib], check=True)

    def open_app(home, **more):
        subprocess.run([sys.executable, "-c", "import ctypes, sys; ctypes.CDLL(sys.argv[1])", lib], env={"HOME": str(home), "PATH": os.environ["PATH"], **more}, check=True)
        return {str(p.relative_to(home)): p.read_bytes() for p in home.rglob("*") if p.is_file()}

    def fresh(n):
        (work / n / "Documents").mkdir(parents=True)
        return work / n

    SET, LIB, EXE, CFG, INPUT = "Documents/madeira.cfg", "Documents/madeira-library.json", f"Documents/wine/drive_c/{build_ipa.GAME_FOLDER}/PlayWizard101.exe", f"Library/Application Support/GameConfigs/{name}", "Documents/madeira-input.json"
    home = fresh("new")
    files = open_app(home)
    need(set(files) == {SET, LIB, EXE, CFG, INPUT, "prefs.txt"}, "a new install gets the launcher, the game entry, its config, settings and touch input")
    need(json.loads(files[LIB]) == {"version": 1, "entries": [entry]}, "Wizard101 is in the library")
    need(files[EXE] == (ROOT / "launcher/PlayWizard101.exe").read_bytes(), "the launcher is whole")
    need(files["prefs.txt"] == b"799960=PlayWizard101.exe;", "Steam starts the launcher")
    need(open_app(home) == files, "opening it again changes nothing")

    record = home / f"Documents/wine/drive_c/{build_ipa.GAME_FOLDER}/../../appmanifest_799960.acf"
    record.resolve().write_text('"AppState"\n{\n\t"appid"\t\t"799960"\n\t"StateFlags"\t\t"1026"\n}\n')
    need("opened.txt" not in open_app(home, SEEN="4"), "a half finished download is not started")
    record.resolve().write_text('"AppState"\n{\n\t"appid"\t\t"799960"\n\t"StateFlags"\t\t"4"\n}\n')
    need("opened.txt" not in open_app(home), "nor is anything before the app's own setup")
    link = open_app(home, SEEN="4").get("opened.txt", b"").decode()
    query = urllib.parse.parse_qs(urllib.parse.urlsplit(link.strip()).query)
    need(link.count("\n") == 1 and link.startswith("wizplay://play?") and query == {"exe": [("C:/" + entry["relativePath"]).replace("/", "\\")]},
         "once installed, opening the app starts Wizard101, once")
    (home / "opened.txt").unlink()
    record.resolve().unlink()

    (home / SET).write_text("jit-pool = 640\nenv.MADEIRA_GOG = 1\n")
    merged = open_app(home)[SET].decode()
    need(merged == build_ipa.SETTINGS + "jit-pool = 640\nenv.MADEIRA_GOG = 1\n" and open_app(home)[SET].decode() == merged, "our settings go before the user's own, once")
    changed_entry = {**entry, "fpsMode": 0, "title": "Mine"}
    (home / LIB).write_text(json.dumps({"entries": [changed_entry], "version": 1}))
    (home / CFG).write_text("# mine\n")
    (home / INPUT).write_text('{"touchMode": false}')
    (home / EXE).write_bytes(b"MZ older")
    (home / "prefs.txt").write_text("1=a.exe;799960=Other.exe;")
    now = open_app(home)
    need(json.loads(now[LIB])["entries"] == [changed_entry] and now[CFG] == b"# mine\n" and now[INPUT] == b'{"touchMode": false}' and now["prefs.txt"] == b"1=a.exe;799960=Other.exe;", "changed settings stay")
    need(now[EXE] == files[EXE], "a newer launcher replaces the old one")

    others = [{"steamAppID": 7999601, "title": 'A "game" [1] {x', "entries": [1, 2], "path": "C:\\a\\"}, {"title": "Zwei – ü"}]
    for label, text in {"compact": json.dumps({"version": 1, "entries": others}), "indented": json.dumps({"entries": others, "version": 1}, indent=2, ensure_ascii=False),
                        "empty": '{ "entries" : [\n ] , "version" : 1 }'}.items():
        home = fresh(label)
        (home / LIB).write_text(text)
        (home / "prefs.txt").write_text("1=a.exe;")
        need(json.loads(open_app(home)[LIB]) == {"version": 1, "entries": [entry] + json.loads(text)["entries"]}, f"other games stay ({label} library)")
        need((home / "prefs.txt").read_text() == "1=a.exe;799960=PlayWizard101.exe;", "and their Steam choices")
    for label, text in {"broken": '{"entries', "unfamiliar": '{"games": []}', "zero bytes": ""}.items():
        home = fresh(label.replace(" ", ""))
        (home / LIB).write_text(text)
        need(open_app(home)[LIB] == text.encode(), f"a library it cannot read is left alone ({label})")

sys.exit(1 if failed else 0)
