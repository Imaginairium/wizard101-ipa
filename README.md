# Wizard101 on iPhone: app source

Add this address as a source in FlareStore, or another app that reads AltStore sources:

    https://raw.githubusercontent.com/Imaginairium/wizard101-ipa/main/apps.json

The app runs your own Steam copy of the Windows game on an iPhone. It is
[Madeira 0.3.6](https://github.com/willfaust/Madeira/tree/v0.3.6) with a launcher, touch controls and settings added. It contains no game
files; you sign in to Steam and install the game there. It needs JIT, so sign it with a development certificate, not a distribution one.

Unofficial: not made or supported by KingsIsle, Valve or the authors of Madeira.

## Source and license

Madeira is under the GNU GPL, version 3 or later, with the additional permission in [LICENSE-EXCEPTION.md](LICENSE-EXCEPTION.md). Its source is at
the link above. The changes are in [source](source), under the same terms ([LICENSE](LICENSE)). To build the IPA from Madeira's own, on Linux with
clang, lld, zip and mingw-w64:

    source/launcher/build.sh
    python3 source/ios/build_ipa.py Madeira-0.3.6.ipa Wizard101.ipa
