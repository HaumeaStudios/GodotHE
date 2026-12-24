<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="misc/he/godot_he_logo_dark.svg">
    <img src="misc/he/godot_he_logo_light.svg" width="520" alt="Godot HE logo">
  </picture>
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="misc/he/readme_editor_dark.webp">
    <img src="misc/he/readme_editor_light.webp" width="850" alt="Godot HE editor with the Bistro demo open">
  </picture>
</p>

<h1 align="center">Godot HE (Haumea Edition)</h1>

<p align="center">
  A lightweight fork of <a href="https://godotengine.org">Godot Engine</a> with a better editor workflow.<br>
  Projects stay fully compatible with official Godot.
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3fb950?style=flat-square" alt="License: MIT"></a>
  <img src="https://img.shields.io/badge/C%2B%2B-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="Language: C++">
  <a href="https://godotengine.org"><img src="https://img.shields.io/badge/based%20on-Godot%20Engine-478cbf?style=flat-square&logo=godotengine&logoColor=white" alt="Based on Godot Engine"></a>
  <img src="https://img.shields.io/badge/projects-compatible%20with%20official%20Godot-478cbf?style=flat-square" alt="Projects: compatible with official Godot">
</p>

## Features

- **Editor layout:** scenes and scripts share one row of tabs, and the bottom panels open as a drawer.
- **Visual Blueprints:** edit GDScript as a node graph. The script is still the only source, so both views stay in sync.
- **Native GDScript:** scripts are compiled to native code on export, for better performance and code that is much harder to recover than the usual byte-code.
- **Protected exports:** game packs are encrypted and authenticated with a key per project, and release games leave out the code of their scripts. Needs the Godot HE export templates.
- **Built-in MCP server:** lets AI assistants inspect and edit the project, run the game and debug it. Off by default.
- **Testing:** run `test_*.gd` scripts from the editor or the command line with `--he-test`, with JUnit reports.
- **Source control:** review changes, commit, switch branches and browse the history with your installed Git.

## Building

Same as [official Godot](https://docs.godotengine.org/en/stable/engine_details/development/compiling/index.html). On Windows:

```
python -m SCons platform=windows target=editor
```

## License

[MIT](LICENSE). Godot Engine: [LICENSE.txt](LICENSE.txt) and [COPYRIGHT.txt](COPYRIGHT.txt). Godot logo by Andrea Calabró, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), with "HE" added. Not affiliated with the Godot Foundation.

The scene in the image is [Bistro-Demo-Tweaked](https://github.com/Jamsers/Bistro-Demo-Tweaked) by John James Gutib, built from the [Lumberyard Bistro Reference Scene](https://github.com/godotengine/godot/issues/74965) by Logan Preshaw, a port of [Amazon Lumberyard Bistro](https://developer.nvidia.com/orca/amazon-lumberyard-bistro). [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), shown in the editor and placed on a 3D monitor.
