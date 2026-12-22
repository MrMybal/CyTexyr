---
id: cooking
title: Prepare textures
description: Cook images, normal maps, ORM materials and HDR cubemaps.
section: Texture tools
order: 2
revision: 2
---

## First texture {#quickstart}

Run the installed `cytexyr_cli` from `bin/`, or add that directory to PATH.
Create a synthetic input, cook it and inspect the result:

```sh
cytexyr_cli synth demo.png --kind gradient --size 256
cytexyr_cli cook demo.png demo.cytex --usage albedo
cytexyr_cli inspect demo.cytex
cytexyr_cli export-png demo.cytex preview.png --mip 0 --layer 0
```

The cooked file contains a full mip chain and BC7 sRGB blocks on PC. Inspection
prints dimensions, format, color space and container metadata. The preview is a
decoded image of the selected mip; it is useful for checking the asset.

## Use the C++ pipeline {#cpp}

```cpp
#include <cytexyr/CyTexyr.h>

cytexyr::Status cookAlbedo() {
    cytexyr::Image source;
    CYTEXYR_RETURN_IF_ERROR(cytexyr::loadImage("demo.png", source));
    cytexyr::TexCookSettings settings;
    std::vector<std::uint8_t> bytes;
    CYTEXYR_RETURN_IF_ERROR(cytexyr::cookToCytex(source, settings, bytes));
    return cytexyr::writeFileBytes("demo.cytex", bytes);
}
```

Link `CyTexyr::CyTexyr`. Default settings target PC, use normal encoding quality,
Kaiser mips and a mip tail with maximum dimension 64. `cookTexture` instead returns
a `CookedTexture` for further processing; `cookToKtx2` serializes KTX2.

## Material maps {#materials}

```sh
cytexyr_cli cook rock_normal.png rock_normal.cytex --usage normal
cytexyr_cli pack-orm ao.png roughness.png metallic.png rock_orm.cytex --toksvig rock_normal.png
cytexyr_cli cook leaves.png leaves.cytex --usage albedo --alpha-coverage 0.5
```

Normal usage selects BC5 on PC and activates normal renormalization. ORM means
R = ambient occlusion, G = roughness, B = metallic. Pass `-` for a missing ORM
source. A Toksvig normal map must match the image dimensions; it widens roughness
at coarse mips, and `--max-size` reduces it along with the image. Alpha coverage
uses the same cutoff as your renderer's alpha test. Colors of albedo and UI images
are weighted by alpha; use `--no-alpha-weight` when they are premultiplied or when
alpha is not an opacity.

## HDR and cubemaps {#hdr}

```sh
cytexyr_cli hdri-to-cubemap sky.exr sky.cytex --size 512
```

HDR environments select BC6H UF16 on PC. Cubemap faces follow +X, -X, +Y, -Y, +Z,
-Z. The cooker preserves the source's linear primaries unless explicitly overridden
through the C++ settings. Select signed BC6H explicitly when negative values matter.

## Output and effort controls {#options}

| CLI option | Meaning |
| --- | --- |
| `--format bc7_srgb` | Override automatic GPU format |
| `--platform pc\|android\|apple` | Select platform format policy |
| `--quality fast\|normal\|high` | Set encoder effort |
| `--filter box\|triangle\|kaiser\|lanczos3` | Choose mip filter |
| `--wrap` | Use repeating texture edges |
| `--no-mips` | Keep only the base level |
| `--max-size N` | Downscale the largest side to N when it is larger |
| `--no-alpha-weight` | Do not weight albedo/UI colors by alpha |
| `--threads N` | Set worker count; bytes remain deterministic |
| `--tail-max N` | Set the classic mip-tail threshold |
| `--svt 128\|256` / `--svt-border 4\|8` | Bake `.cytex` virtual-texture tiles |

Use `.cytex` for streaming and SVT, `.ktx2` for portable texture interchange or
`.dds` for supported DXGI formats. DDS cannot store ASTC. SVT payloads belong to
`.cytex`; KTX2 does not represent them. See [containers](doc:containers#layout).

Use `cytexyr_cli psnr reference.png preview.png` to compare images of matching
dimensions, or add `--alpha` to include alpha. Examples under `examples/` cover
image inspection, PBR cooking, HDR cubemaps and an SVT streaming simulation.
