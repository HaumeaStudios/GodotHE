#!/usr/bin/env python3
"""Downloads the artwork of the upstream release this fork is based on, used by the editor splash screen.

Requires Pillow. The website content is distributed by the Godot Engine contributors under the MIT license.
"""

import io
import os
import re
import sys
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SITE = "https://godotengine.org"
# Twice the size of the splash art area, so it stays sharp on high density screens.
ART_SIZE = (1440, 600)


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "splash-updater"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return response.read()


def upstream_version():
    values = {}
    with open(os.path.join(ROOT, "version.py"), encoding="utf-8") as file:
        exec(file.read(), values)
    return f"{values['major']}.{values['minor']}"


def main():
    from PIL import Image, ImageOps

    version = sys.argv[1] if len(sys.argv) > 1 else upstream_version()
    page = fetch(f"{SITE}/releases/{version}/").decode("utf-8")
    match = re.search(r'<meta property="og:image" content="([^"]+)"', page)
    if not match:
        sys.exit(f"No release artwork found for Godot {version}.")

    art = Image.open(io.BytesIO(fetch(urllib.parse.urljoin(SITE, match.group(1))))).convert("RGB")
    target = os.path.join(ROOT, "main", "splash_he.png")
    ImageOps.fit(art, ART_SIZE, Image.LANCZOS).save(target, optimize=True)
    print(f"Godot {version} artwork saved to {target}")


if __name__ == "__main__":
    main()
