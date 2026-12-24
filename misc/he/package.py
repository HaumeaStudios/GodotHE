#!/usr/bin/env python3

import os
import re
import shutil
import struct
import sys
import zipfile

from methods import get_version_info

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, ROOT)


TEMPLATES = {
    "godot.windows.template_{0}.x86_64.exe": "windows_{0}_x86_64.exe",
    "godot.windows.template_{0}.x86_64.console.exe": "windows_{0}_x86_64_console.exe",
}


def check_no_symbols(path):
    """Release templates must not ship debug records or paths of the build machine."""
    with open(path, "rb") as file:
        data = file.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    symbols, symbol_count = struct.unpack_from("<II", data, pe + 12)
    # Signature, GUID, age and path of the PDB. The engine has those strings on their own too.
    codeview = re.search(rb"RSDS.{20}[^\0]{1,1024}\.pdb\0", data, re.DOTALL | re.IGNORECASE)
    if symbols or symbol_count or codeview:
        raise SystemExit(f"{path} contains debug symbols, build it with debug_symbols=no.")


def check_no_build_paths(path):
    with open(path, "rb") as file:
        if ROOT.encode() in file.read():
            raise SystemExit(f"{path} contains the path of the build machine.")


def package_templates(source, target, info):
    folder = os.path.join(target, "export_templates")
    found = []
    for kind in ("release", "debug"):
        for built, name in TEMPLATES.items():
            path = os.path.join(source, built.format(kind))
            if os.path.exists(path):
                check_no_symbols(path)
                check_no_build_paths(path)
                found.append((path, name.format(kind)))
    if not found:
        print("No export templates in bin/, the package will not have any.")
        return
    os.makedirs(folder, exist_ok=True)
    for path, name in found:
        shutil.copy2(path, os.path.join(folder, name))
    version = "{major}.{minor}".format(**info)
    if info["patch"]:
        version += ".{patch}".format(**info)
    version += f".{info['status']}"
    with open(os.path.join(folder, "version.txt"), "w", newline="\n") as file:
        file.write(version + "\n")
    # The same files as an archive for "Manage Export Templates > Install from File".
    with zipfile.ZipFile(target + "_export_templates.tpz", "w", zipfile.ZIP_DEFLATED) as archive:
        for entry in sorted(os.listdir(folder)):
            archive.write(os.path.join(folder, entry), "templates/" + entry)


def main():
    info = get_version_info("", silent=True)
    number = "{major}.{minor}".format(**info)
    if info["patch"]:
        number += ".{patch}".format(**info)
    name = f"Godot_v{number}-{info['status']}_win64"

    source = os.path.join(ROOT, "bin")
    target = os.path.join(source, "release", name)
    os.makedirs(target, exist_ok=True)

    built = "godot.windows.editor.x86_64"
    check_no_build_paths(os.path.join(source, f"{built}.exe"))
    shutil.copy2(os.path.join(source, f"{built}.exe"), os.path.join(target, f"{name}.exe"))
    shutil.copy2(os.path.join(source, f"{built}.console.exe"), os.path.join(target, f"{name}_console.exe"))
    for entry in os.listdir(source):
        if entry.endswith(".dll"):
            shutil.copy2(os.path.join(source, entry), target)
    for entry in ("LICENSE", "LICENSE.txt", "COPYRIGHT.txt"):
        shutil.copy2(os.path.join(ROOT, entry), target)
    package_templates(source, target, info)

    print(target)


if __name__ == "__main__":
    main()
