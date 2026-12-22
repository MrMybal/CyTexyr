---
id: processing
title: Color and mipmaps
description: Keep color, normal vectors, roughness and alpha correct through filtering.
section: Texture tools
parent: cooking
order: 3
revision: 2
---

## Color spaces {#color}

Every `Image` and `TextureAsset` carries a `ColorSpace`. LDR image loading defaults
to sRGB; HDR/EXR defaults to linear; containers carry their own metadata. Override
incorrect input tagging with `ImageLoadOptions` before processing.

| Space | Primaries and transfer | Typical data |
| --- | --- | --- |
| `linear` | Rec.709, D65, linear | Scene-linear color and HDR |
| `srgb` | Rec.709, D65, sRGB transfer | Albedo and UI |
| `acesCg` | AP1, approximately D60, linear | ACEScg content |
| `rec2020` | BT.2020, D65, linear | Wide-gamut color |
| `displayP3` / `displayP3Linear` | P3-D65, sRGB transfer / linear | Display P3 content |
| `data` | No color transform | Normals, masks, ORM and roughness |

`convertColorSpace` includes primary conversion and Bradford white adaptation.
Alpha is not color-converted. Mark non-color maps as data: gamma correction
changes their numerical meaning.

## Filtering in linear light {#filtering}

The cooker converts to linear float32, optionally downsizes, generates mips,
encodes the destination transfer and compresses blocks. `generateMipmaps` works
on `rgba32Float` and handles the transfer for color-tagged input. `resizeImage`
with a `MipSettings` reduces every layer the way a mip is built. The variant that
takes a filter works on the stored values of layer 0; convert to linear first when
calling that one.

Choose Box for a compact average, Triangle for a tent, Kaiser for the default
sharp filter or Lanczos3 for a windowed sinc. Arbitrary sizes, arrays and 3D mips
are supported. `ValueClamp::automatic` restricts values to the base-level range
to control ringing, and `resizeImage` keeps to the range of its source. Use
`MipWrap::wrap` for tiling assets and `clamp` otherwise. NaN texels count as 0 and
infinite ones as 65504, so a single one no longer spreads over the small mips.

Scalar, SSE2, AVX2, AVX-512, NEON and SVE kernels are selected at runtime when
compiled for the target. Strict operation ordering keeps output deterministic
across backends and worker counts.

## Normal maps and roughness {#normal-maps}

Set `TextureUsage::normalMap`, or enable `MipSettings::normalMap` for a direct
mip-generation call. Vectors are decoded, filtered before normalization, then
renormalized at each mip. `normalsUnorm` describes the common `n * 0.5 + 0.5`
storage convention. BC5 stores X/Y; reconstruct Z in the shader:

```hlsl
float2 xy = sampleRG * 2.0 - 1.0;
float z = sqrt(max(0.0, 1.0 - dot(xy, xy)));
```

For specular anti-aliasing, assign a same-size normal map to
`MipSettings::toksvigNormalMap`. `roughnessChannel` defaults to 1 (ORM's G), and
`toksvigStrength` defaults to 1. The filter raises roughness according to normal
dispersion. Keep the referenced image alive for the entire call.

## Alpha, cubemaps and channel packing {#alpha-cubes}

Enable `preserveAlphaCoverage` and set `alphaCutoff` to the renderer's threshold.
CyTexyr rescales alpha at each mip to retain the base-level passing fraction.
This is useful for foliage and fences; it is separate from alpha blending.

For albedo and UI usage, `MipSettings::alphaWeighting` weights colors by alpha, so
what transparent texels hide does not darken the visible ones at a distance. Set
it to `AlphaWeighting::off` for premultiplied colors, or when alpha is not an
opacity; set it to `on` for other usages. Layers of constant alpha are unchanged.

Cubemaps use +X, -X, +Y, -Y, +Z, -Z. `cubemapEdgeFix` averages matching edges and
corners after filtering. `equirectToCubemap` and `cubemapToEquirect` convert HDRI
projections, in linear light like the edge fix: sRGB images are decoded first and
encoded again. `packChannels` supports channel sources, constants and inversion;
`packOrm` uses AO/roughness/metallic in RGB. Swizzle and alpha premultiplication
helpers operate on `rgba32Float` images.
