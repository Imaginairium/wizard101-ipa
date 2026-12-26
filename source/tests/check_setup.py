#!/usr/bin/env python3
"""Reads madeira/Wizard101.madeirasetup with Madeira's own Swift code.

  python3 tests/check_setup.py <Madeira checkout>        needs swiftc; --docker uses Swift from Docker

The setup reader, the touch control types and the controller template are cut out of the
checkout and compiled, so a format change in a newer Madeira fails here and not on the phone.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SETUP = ROOT / "madeira" / "Wizard101.madeirasetup"
IMAGE = "swift:6.1-noble"


def block(source, start):
    """A top-level declaration, from its first line to its closing brace in column 0."""
    match = re.search("^" + re.escape(start) + r"[^\n]*\{.*?^\}$", source, re.S | re.M)
    assert match, f"{start} is no longer in this Madeira"
    return match.group(0)


MAIN = r'''
import Foundation
func need(_ ok: Bool, _ what: String) { print((ok ? "ok    " : "FAIL  ") + what); if !ok { failures += 1 } }
var failures = 0
let setup = try GameSetup(data: try Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1])))
need(setup.match(steamAppID: nil, program: "PlayWizard101.exe") == 2, "Madeira offers the setup for the launcher")
need(setup.safeConfig.dropped == 0 && !setup.configLines.isEmpty, "every config line passes Madeira's filter")
need(setup.launchArguments == "-L login.us.wizard101.com 12000", "launch arguments")
let known = Set(CommandLine.arguments[2].split(separator: ",").map(String.init))
need(Set(setup.entry.keys).isSubset(of: known), "every setting is a field of LibraryEntry")
struct Typed: Decodable {
    var arguments: String; var resolution: String; var display: String; var fpsMode: Int; var landscape: String
    var touchControls: Bool; var controlOpacity: Double; var controls: [TouchControl]
    var controllerMode: String; var controllerBinds: [String: ControlAction]
}
let entry = try JSONDecoder().decode(Typed.self, from: try JSONSerialization.data(withJSONObject: setup.entry))
need(Set(entry.controls.map(\.id)).count == entry.controls.count, "\(entry.controls.count) touch buttons decode, each with its own id")
need(entry.controls.contains { $0.action == .mouseRight && $0.dragMouse == true }, "the camera button drags the mouse")
need(entry.controls.contains { $0.action == .keyboardToggle }, "a button opens the keyboard, for the login")
let W = 874.0, H = 402.0
let boxes = entry.controls.map { c -> (Double, Double, Double, Double) in
    let d = 64 * c.scale; return (c.nx * W - d / 2, c.ny * H - d / 2, d, d)
}
need(boxes.allSatisfy { $0.0 >= 62 && $0.0 + $0.2 <= W - 62 && $0.1 >= 0 && $0.1 + $0.3 <= H - 21 }, "buttons keep clear of the notch and home indicator")
var clear = true
for i in boxes.indices { for j in boxes.indices where j > i {
    let a = boxes[i], b = boxes[j]
    let dx = a.0 + a.2 / 2 - b.0 - b.2 / 2, dy = a.1 + a.3 / 2 - b.1 - b.3 / 2
    if (dx * dx + dy * dy).squareRoot() < (a.2 + b.2) / 2 { clear = false }
} }
need(clear, "no two buttons overlap")
let pad = PadBindings.build(controls: entry.controls, binds: entry.controllerBinds)
need(Set(entry.controllerBinds.keys).isSubset(of: Set(PadBindings.buttonNames)), "controller button names")
need(pad.buttons["X"] == .key(0x58) && pad.buttons["LT"] == .mouseRight && pad.leftStick == .joystickWASD && pad.rightStick == .none,
     "controller: X interacts, LT turns the camera with the right stick, left stick walks")
exit(failures == 0 ? 0 : 1)
'''


def main():
    app = Path(sys.argv[1]) / "app" / "Madeira"
    read = lambda name: (app / name).read_text(encoding="utf-8")
    content, library = read("ContentView.swift"), read("Library.swift")
    share = re.sub(r"^import (SwiftUI|UIKit|UniformTypeIdentifiers)\n", "", read("GameSetupShare.swift").split("// MARK: Views")[0], flags=re.M)
    types = "import Foundation\nenum MadeiraConfig { static func flag(_ name: String, fallback: Bool = true) -> Bool { fallback } }\n"
    types += "enum TouchPadAction { static let dpad8 = \"D8\" }\n"
    types += block(content, "enum ControlAction") + "\n" + block(content, "struct TouchControl:") + "\n"
    types += block(read("PadKeyboardMouse.swift"), "struct PadBindings") + "\n"
    fields = re.findall(r"^    var (\w+)", block(library, "struct LibraryEntry"), re.M)
    # /tmp by name so the same path works inside the container.
    with tempfile.TemporaryDirectory(dir="/tmp") as work:
        work = Path(work)
        for name, text in {"Share.swift": share, "Types.swift": types, "main.swift": MAIN}.items():
            (work / name).write_text(text, encoding="utf-8")
        (work / "setup").write_bytes(SETUP.read_bytes())
        command = f"cd {work} && swiftc -swift-version 5 -suppress-warnings Share.swift Types.swift main.swift -o t && ./t setup {','.join(fields)}"
        docker = "--docker" in sys.argv
        run = ["docker", "run", "--rm", "--network", "none", "-v", f"{work}:{work}", IMAGE] if docker else []
        sys.exit(subprocess.run(run + ["bash", "-c", command]).returncode)


main()
