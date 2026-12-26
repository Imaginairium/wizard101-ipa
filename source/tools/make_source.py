#!/usr/bin/env python3
"""Writes the source file FlareStore reads (AltStore's format) for a finished IPA.

  python3 tools/make_source.py Wizard101.ipa owner/repository "What is new" apps.json
"""
import datetime
import json
import os
import plistlib
import sys
import zipfile

ABOUT = ("Runs your own Steam copy of Wizard101 through Madeira 0.3.6. The game is not included. "
         "Not made or supported by KingsIsle, Valve or the authors of Madeira.")


def identifiers(source):
    return source["identifier"], [a["bundleIdentifier"] for a in source["apps"]]


def main(ipa, repository, news, out):
    with zipfile.ZipFile(ipa) as z:
        info = plistlib.loads(z.read("Payload/Madeira.app/Info.plist"))
    version = info["CFBundleShortVersionString"]
    size, day = os.path.getsize(ipa), datetime.date.today().isoformat()
    icon = f"https://raw.githubusercontent.com/{repository}/main/icon.png"
    link = f"https://github.com/{repository}/releases/download/v{version}/Wizard101.ipa"
    app = {
        "name": "Wizard101", "bundleIdentifier": info["CFBundleIdentifier"], "developerName": "Unofficial",
        "subtitle": "Unofficial launcher app", "localizedDescription": ABOUT, "iconURL": icon, "tintColor": "201836", "category": "games",
        "versions": [{"version": version, "buildVersion": info["CFBundleVersion"], "date": day, "size": size, "downloadURL": link,
                      "minOSVersion": info["MinimumOSVersion"], "localizedDescription": news}],
        # The older form of the same, for apps that do not read "versions".
        "version": version, "versionDate": day, "versionDescription": news, "downloadURL": link, "size": size,
        "appPermissions": {"entitlements": [], "privacy": {}},
    }
    source = {"name": "Wizard101 on iPhone", "identifier": "com.wizard101mobile.source", "iconURL": icon, "apps": [app], "news": []}
    if os.path.exists(out):  # FlareStore takes a source or app with another identifier for a new one, not for an update
        with open(out, encoding="utf-8") as f:
            assert identifiers(json.load(f)) == identifiers(source), "the source's or the app's identifier changed"
    with open(out, "w", encoding="utf-8") as f:
        json.dump(source, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main(*sys.argv[1:])
