# Color management and mipmaps

## Color spaces

Every `Image` and `TextureAsset` carries an explicit `ColorSpace`:

| `ColorSpace` | Primaries | Transfer | Typical use |
| --- | --- | --- | --- |
| `linear` | Rec.709 / sRGB (D65) | linear | scene-linear working space, HDR environments |
| `srgb` | Rec.709 (D65) | sRGB (IEC 61966-2-1) | 8-bit albedo / UI |
| `acesCg` | ACES AP1 (~D60) | linear | ACEScg render pipelines (Cyveyl OpenPBR + AgX) |
| `rec2020` | BT.2020 (D65) | linear | wide-gamut HDR |
| `displayP3` | P3-D65 | sRGB | wide-gamut 8-bit color |
| `displayP3Linear` | P3-D65 | linear | |
| `data` | - | - | normals, masks, ORM, roughness: never converted |

Files that do not state their color space get a default: sRGB for 8 and 16-bit PNG / JPG / TGA / BMP,
linear for HDR / EXR. A legacy DDS (no DX10 header) is taken as sRGB when it is loaded with the usage
`albedo` or `ui`, and as linear otherwise. `ImageLoadOptions::overrideColorSpace` replaces it.

`colorConversionMatrix(from, to)` is computed in double precision from the chromaticities, with
Bradford chromatic adaptation when white points differ (ACES <-> D65). Regression tests check the
published matrices (sRGB -> ACEScg / Rec.2020 / Display P3 to 2-3e-4), white preservation and
A -> B -> A identity for every pair.

## SIMD transfer functions

`decodeTransfer` / `encodeTransfer` / `applyColorMatrix` run the kernels of `src/simd/`:
`pow(x, 2.4)` is `exp2(2.4 * log2(x))` with an exponent split + atanh series for `log2` and a
degree-7 polynomial for `exp2`. All backends (scalar, SSE2, AVX2, AVX-512, NEON, SVE) execute the
same IEEE operation sequence without FMA, so their outputs are **bit-identical**; the maximum
relative error against `std::pow` is below 1e-6 (measured 7e-7). Negative values are mirrored
(extended sRGB), alpha is never touched, HDR inputs stay finite.

## Linear-light rule

All filtering (mips, resize, HDRI <-> cubemap) is performed on linear float32. The cooker converts
the source to `linearColorSpaceOf(target)`, filters, then re-encodes the transfer function for
8-bit / BCn / ASTC LDR targets. A black/white sRGB checkerboard therefore mips to 0.7354 encoded
(50 % linear grey), never to the darkened 0.5 of a gamma-space average (tested for every filter).

Filters have negative lobes and matrices negative terms, so one infinite texel would give NaN
(`inf - inf`, `inf * 0`) over its whole footprint. Before any weighted sum NaN counts as 0 and
infinities (or magnitudes above 1e18, a sun written as `FLT_MAX`) as +-65504, the largest half float.
`generateMipmaps` keeps mip 0 as is; the cooker cleans mip 0 of color images too, because a GPU
filter has the same problem.

## Mip filters (`MipGenerator.h`)

| Filter | Kernel | Radius (destination texels) |
| --- | --- | --- |
| `box` | 1 inside \|x\| < 0.5 | 0.5 |
| `triangle` | 1 - \|x\| | 1 |
| `kaiser` (default) | sinc(x) * I0(4 sqrt(1 - (x/3)^2)) / I0(4) | 3 |
| `lanczos3` | sinc(x) sinc(x/3) | 3 |

Weights are computed per destination texel for arbitrary (NPOT) sizes, normalized, separable
(X, then Y, then Z for volumes) and evaluated by the SIMD kernels (`resampleRowRgba`,
`weightedSumRows`). `MipWrap::wrap` for tiling textures, `clamp` otherwise. `ValueClamp::automatic`
clamps every channel to the range of mip 0, removing Lanczos / Kaiser ringing (`resizeImage` does the
same with the range of its source). Each level is
filtered from the previous one; levels are bit-identical for any backend and job system.

## Colors and alpha

With `MipSettings::alphaWeighting` (automatic: on for the usages `albedo` and `ui`) a color counts in
proportion to its alpha: rgb is multiplied by `alpha + 1/4096`, filtered with it, and divided back.
Transparent texels no longer tint the visible ones, which gave foliage dark fringes at a distance
(green 204 on transparent black fell to 164 at mip 2). The small constant keeps the colors of areas
that are transparent throughout. Color and weight go through the same filter, so a texture of one
color keeps it in every texel, whatever the ringing. Layers of constant alpha skip the step and are
unchanged. Turn it off (`AlphaWeighting::off`, `--no-alpha-weight`) for premultiplied colors, or when
alpha holds something else than an opacity.

`resizeImage(src, w, h, MipSettings, out)` reduces every layer the way a mip is built (linear light,
clamp, alpha weighting and coverage, unit normals, Toksvig, cube edges); halving the size gives mip 1
bit for bit. `maxDimension` uses it with the Kaiser filter; the Toksvig map, given at the size of the
source, is reduced along with the image, and the relief lost on the way widens the roughness of mip 0.
A map that already has the reduced size is used as is, for the mips below. The older `resizeImage(src, w, h, filter, wrap, out)`
filters the stored values of layer 0.

## Normal maps

For `TextureUsage::normalMap` (or `MipSettings::normalMap`) vectors are decoded from unorm, filtered
unnormalized, renormalized on every mip (unit length to < 1e-5 in tests) and re-encoded. BC5 keeps
X/Y; shaders reconstruct `z = sqrt(1 - x^2 - y^2)` (mean angular error 0.25 deg in tests).

## Toksvig roughness anti-aliasing

When `MipSettings::toksvigNormalMap` is set, CyTexyr box-averages the unit normals of mip 0 over the
footprint of every texel; the length `r = |avg|` measures normal dispersion. The roughness channel
(`roughnessChannel`, G of ORM by default) is widened with the Toksvig factor in the Blinn-Phong /
Beckmann equivalence used for GGX:

```text
alpha = rho^2,  s = 2 / alpha^2 - 2,  s' = s r / (r + strength * s (1 - r)),
alpha'^2 = 2 / (s' + 2),  rho' = max(rho, alpha'^(1/2))
```

Flat normals leave roughness untouched; +-45 deg high-frequency bumps raise roughness 0.30 -> 0.82
at mip 1 (tested), which removes specular shimmering in Cyveyl.

## Alpha-test coverage preservation

With `preserveAlphaCoverage`, the fraction of texels with `alpha >= alphaCutoff` at mip 0 is the
target for every mip: alpha is multiplied by the scale (at most 64) that gives the closest texel
count, then clamped to 1. A whole interval of scales gives the same count. When 1 belongs to it alpha
is left alone (an opaque texture stays opaque); otherwise the threshold is put halfway between the
last covered texel and the first uncovered one, so that neither sits right at the cutoff, where
bilinear filtering would lose it. Tested on a foliage mask: texel count drift 10 % without, 0.6 % with
preservation (< 2 % required) for every mip down to 8x8; on-screen (bilinear) drift 15 % without, 3.3 %
with.

## Cubemaps

Faces follow the D3D / Vulkan convention. `equirectToCubemap` / `cubemapToEquirect` supersample
(2x2 by default) with bilinear lookups and are multithreaded deterministically. Both, and
`fixCubemapEdges`, average in linear light: images whose color space has the sRGB curve are decoded
first and keep their color space on output. `fixCubemapEdges`
(automatic in mip generation, `cubemapEdgeFix`) replaces edge texels by the average of the texels
meeting at that cube edge (2 faces) or corner (3 faces), computed from directions so that it is
orientation-proof; seams are byte-identical after the fix.

## Channel packing

`packChannels` combines channels of up to four images (with constants and inversion, e.g.
gloss -> roughness); `packOrm` builds the R = AO, G = roughness, B = metallic convention.
`swizzleChannels`, `premultiplyAlpha` and `unpremultiplyAlpha` operate on rgba32Float images.
