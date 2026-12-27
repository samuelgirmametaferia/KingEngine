# KingEngine

A real-time 3D engine in C++. It draws with Direct3D 11 on Windows, OpenGL on macOS and WebGL2 in
the browser, from one set of engine sources and HLSL shaders. The main scene is Killian Court at MIT.

![Killian Court in the afternoon](docs/images/day.jpg)
![Killian Court at night](docs/images/night.jpg)

## Features

- Forward PBR shading, HDR, bloom, auto exposure and tone mapping
- Cascaded sun shadows with soft filtering
- Screen-space ambient occlusion, bounce light and image-based sky lighting
- Planar reflections on water
- Light shafts, lamp glow and lens flare
- Instanced grass and trees with wind, levels of detail and light through leaves
- Any time of day, with a night sky baked from a star catalogue
- First-person walking with collision, stairs and jumping
- An on-screen panel for scenes, time, quality and effects

## Build

### macOS

```sh
brew install cmake sdl3 glslang spirv-cross
cmake -B build-mac
cmake --build build-mac -j
build-mac/King --scene campus
```

### Web

With the Emscripten SDK active:

```sh
emcmake cmake -B build-web
cmake --build build-web -j
python3 -m http.server -d web
```

### Windows

With Visual Studio 2022 and the Windows SDK:

```sh
cmake -B build
cmake --build build --config Release
```

The Windows build has not been tested since the macOS and web versions were added.

## Controls

| Key | Action |
|---|---|
| Click, Esc | capture, release the mouse |
| W A S D | walk |
| Shift, Space | run, jump |
| 1 to 9, 0 | scenes |
| H | hide the panel |

`King --help` lists the command-line options, including screenshots, recording and benchmarks.

## Source

| Path | Contents |
|---|---|
| `src/king/` | the engine: entities, camera, lights, renderer, interface |
| `src/campus/` | the campus: buildings, trees, traffic, sky |
| `src/scenes/` | scene list and switching |
| `src/platform/` | windows, and Direct3D 11 calls carried out by OpenGL or WebGL2 |
| `assets/shaders/` | HLSL, translated to GLSL when building for macOS and the web |
| `docs/` | [rendering](docs/rendering.md), [materials and shaders](docs/materials.md) |

## Tests

`src/campus/tools/walk_test.sh` walks the campus and fails if the camera can pass into a wall or object. `tests/flicker.swift` records moving shots and measures brightness changes between frames.

## AI use

Samuel Girma Metaferia wrote the original Direct3D 11 engine and directed the design. The macOS and
web versions and the campus scene were written with an AI coding assistant.

## Credits

Textures, skies and models are listed with their licences in
[assets/campus/CREDITS.md](assets/campus/CREDITS.md). Map data © OpenStreetMap contributors, ODbL.
