---
id: licensing
title: Licenses and redistribution
description: Identify the application license and the notices required for each library layer.
section: Reference
order: 10
revision: 2
---

## CyTexyr license {#project}

CyTexyr uses the MIT License, Copyright (c) 2026 MrMybal CyberAlien.
The full license is in the repository's `LICENSE` and installed under
`share/CyTexyr/`. Preserve the license text when redistributing covered code.

## Bundled C++ components {#components}

| Component | Terms | Scope |
| --- | --- | --- |
| stb_image 2.32 / stb_image_write 1.18 | MIT or public domain / Unlicense | ImageIo image codecs |
| tinyexr, pinned basis_universal copy | BSD-3-Clause and OpenEXR notice | ImageIo EXR |
| miniz 3.1.0 | MIT | ImageIo deflate backend |
| bc7enc_rdo, pinned revision | MIT or Unlicense for the selected files | Cook BC1/3/4/5/7 encoders |
| bcdec 0.985 | MIT or Unlicense | Cook block decoding |
| astc-encoder 5.3.0 | Apache-2.0 | Cook, only with ASTC enabled |

`third_party/manifest.json` identifies upstream revisions and file hashes.
Full notices live in `third_party/licenses/` and install to
`share/CyTexyr/licenses/`. A runtime-only consumer links none of these C++
components. Tools containing ImageIo/Cook need the notices for their included
components; ASTC remains optional. The table is an index, not a substitute for
the complete notices.

## Documentation reader {#reader}

The included HTML manual uses CyDoc 0.2.0 (MIT). Its runtime distribution carries
dependency notices in `Documentation/DocData/`; preserve the complete directory.
CyDoc's generator is a separate development tool, not a C++ runtime dependency.
Node.js is needed only to regenerate the manual. No optional media engine is
enabled in this text-only export.

## Optional profiling {#tracing}

CyInsightLib 0.1.1 uses the MIT License, Copyright (c) 2026 Cyberalien. It is an
optional dependency only when `CYTEXYR_TRACE=ON`; its notice accompanies the fetched
package and this manual's `DocData/assets/licenses/CyInsightLib.LICENSE.txt`.
Preserve it when distributing the profiling runtime. No vendored codec is instrumented.
