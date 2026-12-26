#!/usr/bin/env python3
"""Makes Wizard101.ipa: Madeira's own IPA with the launcher, its controls and settings already inside.

  python3 ios/build_ipa.py Madeira-0.3.6.ipa Wizard101.ipa      needs clang, lld and zip; no Mac

The app gets one extra library (setup.c), which it loads as it opens, and the files that library puts in place.
It has its own identifier, name and icon, so it is installed beside Madeira, with its own games and settings. In
Madeira's code only the name of its own links is changed, so that they open this app and not Madeira. The IPA
is unsigned in effect, as Madeira's is: the app that installs it signs it.
"""
import json
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.parse
import uuid
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_setup  # noqa: E402

BUNDLE_ID = "com.wizard101mobile.app"
WAS_ID = "com.willfaust.madeora"
SCHEME = "wizplay"  # as long as "madeira", so that the text in the program can be replaced
KNOWN = ("0.3.6", "306")  # the Madeira this was checked against
APP = "Payload/Madeira.app/"
LIBRARY = "@rpath/Wizard101Setup.dylib"
PROGRAM = "PlayWizard101.exe"
STEAM_APP = 799960
# Where Madeira installs Steam's Wizard101, on drive C.
GAME_FOLDER = "Program Files (x86)/Steam/steamapps/common/Wizard101"
WINDOWS_FOLDER = "C:\\" + GAME_FOLDER.replace("/", "\\")
# Madeira's switches, each one off. The first line marks them as added, so it stays as it is.
SETTINGS = "# Added by the Wizard101 app. Lines further down win over these.\n" + "".join(f"env.MADEIRA_{name} = 0\n" for name in (
    "EPIC", "GOG", "EA", "AMAZON", "ITCH", "GAMEJOLT", "BATTLE_NET",  # the other stores
    "UPDATE_CHECK", "LOG_OUTBOX", "GET_HELP", "GET_HELP_OFFER", "RATE_PROMPT",  # Madeira's own versions and reports
    "CHRISTMAS_LOOK"))
NOTICE = """This is Madeira {version} (https://github.com/willfaust/Madeira), modified on 2026-12-26:
a library that sets up Wizard101 (Frameworks/Wizard101Setup.dylib) and the Wizard101 folder were added; the
app's name, version, identifier, icon and link were changed, and the key for reporting to Madeira's team was removed. Madeira is under the GNU GPL, version 3 or later, with
the additional permission in its LICENSE-EXCEPTION.md; the changes are under the same terms.
Madeira's source is at the address above, tag v{version}. The source of the changes, with the scripts that build them:
https://github.com/Imaginairium/wizard101-ipa
Not made or supported by Madeira's authors or by KingsIsle.
"""


def config_name(windows_path):
    """The file Madeira keeps a game's own settings in (GameProfiles.swift, LibraryPrefs.stableHash)."""
    h = 0xCBF29CE484222325
    for b in windows_path.lower().encode():
        h = (h ^ b) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}.cfg"


def library_entry():
    return {
        "id": str(uuid.uuid5(uuid.NAMESPACE_URL, "wizard101-mobile/entry")).upper(),
        "title": "Wizard101", "steamAppID": STEAM_APP, "relativePath": GAME_FOLDER, "bits": 64,
        "reducedX87": False, "liveLogs": False, "performance": False,
        **build_setup.SETUP["entry"],
        "arguments": "",  # the launcher adds what the Steam version needs
    }


def add_library(binary):
    """Adds a load command for our library to a 64-bit Mach-O file, in the free space after the others."""
    data = bytearray(binary)
    magic, cpu, _, kind, count, size, _, _ = struct.unpack_from("<8I", data)
    assert (magic, cpu, kind) == (0xFEEDFACF, 0x0100000C, 2), "not an arm64 app"
    at, first = 32, len(data)
    for _ in range(count):
        command, length = struct.unpack_from("<2I", data, at)
        if command == 0x19:  # LC_SEGMENT_64
            for s in range(struct.unpack_from("<I", data, at + 64)[0]):
                offset = struct.unpack_from("<I", data, at + 72 + 80 * s + 48)[0]
                first = min(first, offset or first)
        at += length
    assert at == 32 + size
    name = LIBRARY.encode() + b"\0"
    name += bytes(-len(name) % 8)
    command = struct.pack("<6I", 0xC, 24 + len(name), 24, 2, 0x10000, 0x10000) + name  # LC_LOAD_DYLIB
    assert at + len(command) <= first and not any(data[at:at + len(command)]), "no room for a load command"
    data[at:at + len(command)] = command
    struct.pack_into("<2I", data, 16, count + 1, size + len(command))
    return bytes(data)


def use_own_link(binary):
    """LocalDevVPN goes back to the app that owns this link once it is connected (JITSetup.swift)."""
    old = b"localdevvpn://enable?scheme=madeira\0"
    assert binary.count(old) == 1, "Madeira asks LocalDevVPN in another way now"
    return binary.replace(old, b"localdevvpn://enable?scheme=" + SCHEME.encode() + b"\0")


# Where Madeira's code has the name of its links: the shortcut to a game, what opens it, and the return from the JIT shortcut.
LINK_USES = {"_$s7Madeira14ShortcutRouterC4link3forS2S_tFZ": 0x100B7EF0C, "_$s7Madeira14ShortcutRouterC6handleyy10Foundation3URLVF": 0x100B7F230,
             "_$s7Madeira18JITNetworkShortcutC6handleySb10Foundation3URLVF": 0x1027F8828}
BASE = 0x100000000


def page_address(first, second, at):
    """The address that adrp + add at `at` make, and the register."""
    page = (first >> 5 & 0x7FFFF) << 2 | first >> 29 & 3
    page -= (page & 0x100000) << 1
    assert first & 0x9F000000 == 0x90000000 and second & 0xFFC00000 == 0x91000000 and first & 31 == second & 31 == second >> 5 & 31
    return (at >> 12) + page << 12 | second >> 10 & 0xFFF, first & 31


def rename_links(binary):
    """Points those three places at our link's name, which is in the program once: at the end of the LocalDevVPN link."""
    data = bytearray(binary)
    name = data.index(b"?scheme=" + SCHEME.encode() + b"\0") + len("?scheme=") + BASE
    for at in LINK_USES.values():
        old, register = page_address(*struct.unpack_from("<2I", data, at - BASE), at)
        assert data[old - BASE:][:8] == b"madeira\0", "Madeira's code is not where it was"
        pages = (name >> 12) - (at >> 12) & 0x1FFFFF
        struct.pack_into("<2I", data, at - BASE, 0x90000000 | (pages & 3) << 29 | pages >> 2 << 5 | register,
                         0x91000000 | (name & 0xFFF) << 10 | register << 5 | register)
        assert page_address(*struct.unpack_from("<2I", data, at - BASE), at) == (name, register)
    return bytes(data)


def start_link():
    return f"{SCHEME}://play?" + urllib.parse.urlencode({"exe": WINDOWS_FOLDER}, quote_via=urllib.parse.quote)


def rename(info):
    """Madeira's identifier becomes ours, wherever an Info.plist has it."""
    return plistlib.loads(plistlib.dumps(info).replace(WAS_ID.encode(), BUNDLE_ID.encode()))


def build_library(out, work):
    defines = ['-DCONFIG_NAME="%s"' % config_name(WINDOWS_FOLDER), f'-DGAME_FOLDER="{GAME_FOLDER}"', f'-DSTART_LINK="{start_link()}"']
    subprocess.run(["clang", "-target", "arm64-apple-ios18.0", "-Os", "-Wall", "-Wextra", "-ffreestanding", "-fno-stack-protector",
                    *defines, "-c", ROOT / "ios/setup.c", "-o", work / "setup.o"], check=True)
    subprocess.run(["lld", "-flavor", "darwin", "-arch", "arm64", "-platform_version", "ios", "18.0", "26.0", "-dylib", "-adhoc_codesign", "-install_name", LIBRARY,
                    work / "setup.o", ROOT / "ios/libSystem.tbd", ROOT / "ios/CoreFoundation.tbd", ROOT / "ios/libobjc.tbd", "-o", out], check=True)


def main(source, target):
    target = Path(target).resolve()
    with tempfile.TemporaryDirectory() as work, zipfile.ZipFile(source) as ipa:
        work = Path(work)
        app = work / "ipa" / APP
        info = plistlib.loads(ipa.read(APP + "Info.plist"))
        version = info["CFBundleShortVersionString"]
        if (version, info["CFBundleVersion"]) != KNOWN:
            print(f"Note: made for Madeira {KNOWN[0]}, this is {version}. Run tests/check_ipa.py on the result.")
        (app / "Frameworks").mkdir(parents=True)
        (app / "Wizard101").mkdir()

        (app / "Madeira").write_bytes(rename_links(use_own_link(add_library(ipa.read(APP + "Madeira")))))
        (app / "Madeira").chmod(0o755)
        build_library(app / "Frameworks/Wizard101Setup.dylib", work)
        info = rename(info)
        info["CFBundleShortVersionString"] = (ROOT / "VERSION").read_text().strip()  # ours, so that FlareStore sees updates; the build number stays Madeira's
        info["CFBundleDisplayName"] = info["CFBundleName"] = "Wizard101"
        info["CFBundleURLTypes"] = [{"CFBundleURLName": BUNDLE_ID, "CFBundleURLSchemes": [SCHEME]}]
        for key in ("CFBundleDocumentTypes", "UTExportedTypeDeclarations"):  # setup files stay Madeira's to open
            info.pop(key, None)
        # Reports from a changed app would only mislead Madeira's team.
        info.pop("MadeiraGetHelpKey", None)
        (app / "Info.plist").write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_BINARY))

        for name in ipa.namelist():
            if name.startswith(APP + "PlugIns/") and name.endswith(".appex/Info.plist"):
                plist = work / "ipa" / name
                plist.parent.mkdir(parents=True)
                plist.write_bytes(plistlib.dumps(rename(plistlib.loads(ipa.read(name))), fmt=plistlib.FMT_BINARY))
        for icon in (ROOT / "ios/icon").glob("AppIcon*.png"):
            assert APP + icon.name in ipa.namelist(), f"{icon.name} is not an icon of Madeira's"
            shutil.copy(icon, app)

        files = app / "Wizard101"
        shutil.copy(ROOT / "launcher" / PROGRAM, files)
        (files / "entry.json").write_text(json.dumps(library_entry(), ensure_ascii=False), encoding="utf-8")
        (files / "game.cfg").write_text(build_setup.SETUP["config"], encoding="utf-8")
        (files / "madeira.cfg").write_text(SETTINGS, encoding="utf-8")
        (files / "input.json").write_text('{"touchMode": true}\n', encoding="utf-8")  # a tap clicks where the finger is
        (files / "NOTICE.txt").write_text(NOTICE.format(version=version), encoding="utf-8")

        # zip replaces and adds these and copies the other 1.7 GB as it is, still compressed.
        shutil.copy(source, target)
        subprocess.run(["zip", "-q", "-X", "-r", target, "Payload"], cwd=work / "ipa", check=True)
    print(target)


if __name__ == "__main__":
    main(*sys.argv[1:])
