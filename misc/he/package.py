#!/usr/bin/env python3

import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, ROOT)

from methods import get_version_info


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
    shutil.copy2(os.path.join(source, f"{built}.exe"), os.path.join(target, f"{name}.exe"))
    shutil.copy2(os.path.join(source, f"{built}.console.exe"), os.path.join(target, f"{name}_console.exe"))
    for entry in os.listdir(source):
        if entry.endswith(".dll"):
            shutil.copy2(os.path.join(source, entry), target)
    for entry in ("LICENSE", "LICENSE.txt", "COPYRIGHT.txt"):
        shutil.copy2(os.path.join(ROOT, entry), target)

    print(target)


if __name__ == "__main__":
    main()
