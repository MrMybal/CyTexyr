---
id: overview
title: CyTexyr
description: Prepare GPU textures and stream them from your C++ application.
section: Getting started
order: 0
revision: 3
---

## What CyTexyr does {#purpose}

CyTexyr 0.1.2 is a standalone C++20 texture library in the Cyngine ecosystem.
It loads images, manages color, generates mipmaps, encodes GPU blocks and stores
textures in the `.cytex` 1.0 streaming container. The runtime reads cooked data
and schedules mip or Sparse Virtual Texturing (SVT) residency.

Use it in asset tools, material editors, image viewers or a renderer's texture
loader. CyTexyr returns upload-ready bytes; your renderer creates GPU resources,
uploads data, applies barriers and renders feedback. It includes no graphics API headers.

## Choose your workflow {#workflows}

| Goal | Start here |
| --- | --- |
| Build and install the library | [Installation](doc:installation#build) |
| Cook PNG, EXR or other images | [Texture cooking](doc:cooking#quickstart) |
| Preserve normals, roughness and alpha | [Color and mipmaps](doc:processing#normal-maps) |
| Choose BCn or ASTC | [Block compression](doc:compression#formats) |
| Load textures from files or a pak | [Runtime integration](doc:runtime#read) |
| Stream a large virtual texture | [Sparse Virtual Texturing](doc:svt#bake) |
| Find interfaces and error contracts | [Public API](doc:api#modules) |
| Capture timings and worker activity | [CyInsightLib profiling](doc:tracing#build) |

## Library layers {#layers}

| CMake target | Responsibility |
| --- | --- |
| `CyTexyr::Runtime` | `.cytex`, DDS and KTX2 readers, CPU dispatch, jobs, mip streaming and SVT scheduling; C++ standard library only |
| `CyTexyr::ImageIo` | Runtime plus image storage and PNG/JPG/TGA/BMP/HDR/EXR/DDS/KTX2/`.cytex` I/O |
| `CyTexyr::Cook` | ImageIo plus color processing, mipmaps, block encoding and texture baking |
| `CyTexyr::CyTexyr` | Umbrella target containing all three layers |

Link only Runtime in a game that consumes cooked textures. Link the umbrella
target in tools that import and cook source images.
The optional tracing build adds a shared CyInsightLib runtime; the normal build
retains the dependencies listed above.

## Compatibility and scope {#limits}

Windows x64 builds and an Android ARM64 cross-build are documented for 0.1.1.
Linux/macOS presets are supplied; those platforms and execution on ARM64 still
need target validation. ARM64EC is rejected at configure time. The shared Slang
header needs compilation in the consuming renderer's shader pipeline.

Only raw GPU-block payloads ship today; the CyFold codec identifier reserves a
future integration. BC2 and signed BC4/BC5 encoding, KTX2 supercompression and
16-bit PNG output are unavailable. See [troubleshooting](doc:troubleshooting#unsupported)
and the [repository](https://github.com/MrMybal/CyTexyr) for source and issues.
