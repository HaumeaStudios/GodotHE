#!/usr/bin/env python3
"""Turns the builds in `bin/` into the files of a release.

package.py editor <windows|linux|macos> [arch]   Archive with the editor.
package.py templates <platform>                  Export templates, with the names that the editor expects.
package.py release <folder>                      Joins the results of the other two, which can come from several machines.
"""

import argparse
import hashlib
import json
import os
import re
import runpy
import shutil
import struct
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.path.join(ROOT, "bin")
LICENSES = ("LICENSE", "LICENSE.txt", "COPYRIGHT.txt")
REPOSITORY = "https://github.com/HaumeaStudios/GodotHE"

# In `editor/export/export_template_manager.cpp`.
TEMPLATES = (
    [f"windows_{kind}_{arch}{end}.exe"
        for kind in ("debug", "release") for arch in ("x86_32", "x86_64", "arm64") for end in ("", "_console")]
    + [f"linux_{kind}.{arch}" for kind in ("debug", "release") for arch in ("x86_32", "x86_64", "arm32", "arm64")]
    + [f"web{dlink}{threads}_{kind}.zip"
        for kind in ("debug", "release") for dlink in ("", "_dlink") for threads in ("", "_nothreads")]
    + ["macos.zip", "ios.zip", "visionos.zip"]
    + ["android_debug.apk", "android_release.apk", "android_source.zip", "icudt_godot.dat"]
)  # fmt: skip


def get_version():
    info = runpy.run_path(os.path.join(ROOT, "version.py"))
    number = f"{info['major']}.{info['minor']}"
    if info["patch"]:
        number += f".{info['patch']}"
    return number, info["status"]


NUMBER, STATUS = get_version()
TAG = f"v{NUMBER}-{STATUS}"
TEMPLATES_VERSION = f"{NUMBER}.{STATUS}"
NAME = f"Godot_{TAG}"


def check_windows_program(path):
    """Releases must not ship debug records or paths of the build machine."""
    with open(path, "rb") as file:
        data = file.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    symbols, symbol_count = struct.unpack_from("<II", data, pe + 12)
    # Signature, GUID, age and path of the PDB. The engine has those strings on their own too.
    codeview = re.search(rb"RSDS.{20}[^\0]{1,1024}\.pdb\0", data, re.DOTALL | re.IGNORECASE)
    if symbols or symbol_count or codeview:
        raise SystemExit(f"{path} contains debug symbols, build it with debug_symbols=no.")
    if ROOT.encode() in data:
        raise SystemExit(f"{path} contains the path of the build machine.")


def write_zip(path, files):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for source, name, executable in files:
            info = zipfile.ZipInfo.from_file(source, name)
            info.create_system = 3  # Unix, to keep the permissions.
            info.external_attr = (0o100755 if executable else 0o100644) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            with open(source, "rb") as file, archive.open(info, "w") as entry:
                shutil.copyfileobj(file, entry)


class BundleEnvironment(dict[str, object]):
    """What the functions of the build system that make the bundles of Apple need to know."""

    dev_build = False
    extra_suffix = ""
    module_version_string = ""

    def __init__(self, platform, target):
        super().__init__(platform=platform, target=target, precision="single", bundle_sign_identity="-")
        self.editor_build = target == "editor"
        self["accesskit"] = platform == "ios"
        self["accesskit_sdk_path"] = os.path.join(BIN, "build_deps", "accesskit")
        self["vulkan"] = platform == "ios"
        self["vulkan_sdk_path"] = ""
        if platform != "macos":
            self["MODULES_EXTERNAL"] = ["_camera"]

    class Dir:
        def __init__(self, path):
            self.abspath = os.path.join(ROOT, path.lstrip("#"))


def generate_bundle(platform, target):
    sys.path[:0] = [ROOT, os.path.join(ROOT, "platform", platform)]
    __import__("methods")  # Has to be first, since it and `platform_methods` import each other.
    builders = __import__(f"platform_{platform}_builders")
    builders.generate_bundle(None, None, BundleEnvironment(platform, target))


def package_editor(platform, arch, output):
    os.makedirs(output, exist_ok=True)
    licenses = [(os.path.join(ROOT, name), name, False) for name in LICENSES]
    if platform == "macos":
        generate_bundle("macos", "editor")
        app = os.path.join(BIN, "Godot HE.app")
        shutil.rmtree(app, ignore_errors=True)
        os.rename(os.path.join(BIN, "godot_macos_editor.app"), app)
        subprocess.run(["codesign", "--verify", "--deep", "--strict", app], check=True)
        path = os.path.join(output, f"{NAME}_macos.universal.zip")
        subprocess.run(["ditto", "-c", "-k", "--keepParent", app, path], check=True)
    elif platform == "windows":
        name = f"{NAME}_" + {"x86_64": "win64", "x86_32": "win32", "arm64": "windows_arm64"}[arch]
        built = os.path.join(BIN, f"godot.windows.editor.{arch}")
        files = [(f"{built}.exe", f"{name}.exe", True), (f"{built}.console.exe", f"{name}_console.exe", True)]
        for source, _, _ in files:
            check_windows_program(source)
        path = os.path.join(output, f"{name}.zip")
        write_zip(path, files + licenses)
    else:
        name = f"{NAME}_linux.{arch}"
        path = os.path.join(output, f"{name}.zip")
        write_zip(path, [(os.path.join(BIN, f"godot.linuxbsd.editor.{arch}"), name, True)] + licenses)
    print(path)


def get_template_name(built):
    match = re.fullmatch(r"godot\.windows\.template_(debug|release)\.(\w+?)(?:\.llvm)?(\.console)?\.exe", built)
    if match:
        return f"windows_{match[1]}_{match[2]}{'_console' if match[3] else ''}.exe"
    match = re.fullmatch(r"godot\.linuxbsd\.template_(debug|release)\.(\w+)", built)
    if match:
        return f"linux_{match[1]}.{match[2]}"
    match = re.fullmatch(r"godot\.web\.template_(debug|release)\.wasm32(\.nothreads)?(\.dlink)?\.zip", built)
    if match:
        return f"web{'_dlink' if match[3] else ''}{'_nothreads' if match[2] else ''}_{match[1]}.zip"
    apple = {f"godot_{platform}.zip": f"{platform}.zip" for platform in ("macos", "ios", "visionos")}
    return apple.get(built, built if built.startswith("android_") else "")


def package_templates(platform, output):
    if platform in ("macos", "ios", "visionos"):
        generate_bundle(platform, "template_release")
    os.makedirs(output, exist_ok=True)
    prefix = "android_" if platform == "android" else "linux" if platform == "linux" else platform
    found = 0
    for built in sorted(os.listdir(BIN)):
        name = get_template_name(built)
        if name not in TEMPLATES or not name.startswith(prefix):
            continue
        source = os.path.join(BIN, built)
        if name.endswith(".exe"):
            check_windows_program(source)
        shutil.copy2(source, os.path.join(output, name))
        print(name)
        found += 1
    if not found:
        raise SystemExit(f"There are no export templates of {platform} in {BIN}.")


def hash_file(path):
    with open(path, "rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def package_release(folder):
    """Expects the templates in `templates/` and the editors next to it."""
    templates = os.path.join(folder, "templates")
    shutil.copy2(os.path.join(ROOT, "thirdparty", "icu4c", "icudt_godot.dat"), templates)
    names = sorted(os.listdir(templates))
    if names != sorted(TEMPLATES):
        raise SystemExit(
            f"Missing: {sorted(set(TEMPLATES) - set(names))}. Unknown: {sorted(set(names) - set(TEMPLATES))}."
        )

    version = os.path.join(templates, "version.txt")
    with open(version, "w", newline="\n") as file:
        file.write(TEMPLATES_VERSION + "\n")
    archive_name = f"{NAME}_export_templates.tpz"
    archive = os.path.join(folder, archive_name)
    write_zip(
        archive, [(os.path.join(templates, name), "templates/" + name, False) for name in names + ["version.txt"]]
    )
    if os.path.getsize(archive) >= 2**31:
        raise SystemExit("The archive is too large for the template manager and for GitHub.")

    # The template manager gets this file first. It has the same format as the list of mirrors of Godot.
    manifest = {
        "version": TEMPLATES_VERSION,
        "mirrors": [{"name": "Godot HE (GitHub)", "url": f"{REPOSITORY}/releases/download/{TAG}/{archive_name}"}],
        "files": {
            name: {"size": os.path.getsize(path), "sha256": hash_file(path)}
            for name, path in ((name, os.path.join(templates, name)) for name in names)
        },
    }
    with open(os.path.join(folder, "export_templates.json"), "w", newline="\n") as file:
        json.dump(manifest, file, indent="\t")
        file.write("\n")
    shutil.rmtree(templates)

    with open(os.path.join(folder, "SHA256SUMS.txt"), "w", newline="\n") as file:
        for name in sorted(os.listdir(folder)):
            if name != "SHA256SUMS.txt":
                file.write(f"{hash_file(os.path.join(folder, name))}  {name}\n")
    print("\n".join(sorted(os.listdir(folder))))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    editor = commands.add_parser("editor")
    editor.add_argument("platform", choices=("windows", "linux", "macos"))
    editor.add_argument("arch", nargs="?", default="x86_64")
    editor.add_argument("--output", default=os.path.join(BIN, "release"))
    templates = commands.add_parser("templates")
    templates.add_argument("platform", choices=("windows", "linux", "macos", "ios", "visionos", "android", "web"))
    templates.add_argument("--output", default=os.path.join(BIN, "release", "templates"))
    release = commands.add_parser("release")
    release.add_argument("folder", nargs="?", default=os.path.join(BIN, "release"))
    options = parser.parse_args()

    if options.command == "editor":
        package_editor(options.platform, options.arch, options.output)
    elif options.command == "templates":
        package_templates(options.platform, options.output)
    else:
        package_release(options.folder)


if __name__ == "__main__":
    main()
