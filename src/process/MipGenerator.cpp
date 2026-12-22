#include "cytexyr/process/MipGenerator.h"
#include "detail/FiniteValues.h"
#include "detail/Trace.h"

#include "cytexyr/process/ColorSpace.h"
#include "cytexyr/process/CubemapTools.h"
#include "simd/SimdDispatch.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <numbers>
#include <vector>

namespace cytexyr {

namespace {

double sinc(double x) noexcept {
    if (std::fabs(x) < 1e-9) {
        return 1.0;
    }
    const double px = std::numbers::pi * x;
    return std::sin(px) / px;
}

double besselI0(double x) noexcept {
    double sum = 1.0;
    double term = 1.0;
    const double q = x * x * 0.25;
    for (int k = 1; k < 64; ++k) {
        term *= q / (static_cast<double>(k) * static_cast<double>(k));
        sum += term;
        if (term < sum * 1e-17) {
            break;
        }
    }
    return sum;
}

double kernelD(MipFilter f, double x) noexcept {
    const double a = std::fabs(x);
    switch (f) {
    case MipFilter::box:
        return a < 0.5 ? 1.0 : (a == 0.5 ? 0.5 : 0.0);
    case MipFilter::triangle:
        return a < 1.0 ? 1.0 - a : 0.0;
    case MipFilter::kaiser: {
        constexpr double kWidth = 3.0;
        constexpr double kAlpha = 4.0;
        if (a >= kWidth) {
            return 0.0;
        }
        const double t = a / kWidth;
        return sinc(a) * besselI0(kAlpha * std::sqrt(1.0 - t * t)) / besselI0(kAlpha);
    }
    case MipFilter::lanczos3:
        return a < 3.0 ? sinc(a) * sinc(a / 3.0) : 0.0;
    }
    return 0.0;
}

struct Taps {
    std::uint32_t count = 1; // taps per output texel
    std::vector<std::uint32_t> index;
    std::vector<float> weight;
};

Taps buildTaps(std::uint32_t srcSize, std::uint32_t dstSize, MipFilter filter, MipWrap wrap) {
    Taps t;
    if (srcSize == dstSize) {
        t.count = 1;
        t.index.resize(dstSize);
        t.weight.assign(dstSize, 1.0f);
        for (std::uint32_t i = 0; i < dstSize; ++i) {
            t.index[i] = i;
        }
        return t;
    }
    const double scale = static_cast<double>(srcSize) / static_cast<double>(dstSize);
    const double fs = std::max(1.0, scale);
    const double radius = static_cast<double>(mipFilterRadius(filter)) * fs;
    std::vector<std::vector<std::pair<std::uint32_t, double>>> lists(dstSize);
    std::uint32_t maxCount = 1;
    for (std::uint32_t i = 0; i < dstSize; ++i) {
        const double c = (static_cast<double>(i) + 0.5) * scale;
        const auto first = static_cast<long long>(std::ceil(c - radius - 0.5));
        const auto last = static_cast<long long>(std::floor(c + radius - 0.5));
        double sum = 0.0;
        auto& list = lists[i];
        for (long long j = first; j <= last; ++j) {
            const double w = kernelD(filter, (static_cast<double>(j) + 0.5 - c) / fs);
            if (w == 0.0) {
                continue;
            }
            long long k = j;
            if (wrap == MipWrap::wrap) {
                const long long n = static_cast<long long>(srcSize);
                k = ((j % n) + n) % n;
            } else {
                k = std::clamp<long long>(j, 0, static_cast<long long>(srcSize) - 1);
            }
            // Merge duplicate source indices (clamped edges) to keep the tap count small.
            bool merged = false;
            for (auto& e : list) {
                if (e.first == static_cast<std::uint32_t>(k)) {
                    e.second += w;
                    merged = true;
                    break;
                }
            }
            if (!merged) {
                list.emplace_back(static_cast<std::uint32_t>(k), w);
            }
            sum += w;
        }
        if (list.empty() || sum == 0.0) {
            list.assign(1, {std::min<std::uint32_t>(static_cast<std::uint32_t>(c), srcSize - 1), 1.0});
            sum = 1.0;
        }
        for (auto& e : list) {
            e.second /= sum;
        }
        maxCount = std::max<std::uint32_t>(maxCount, static_cast<std::uint32_t>(list.size()));
    }
    t.count = maxCount;
    t.index.assign(static_cast<std::size_t>(dstSize) * maxCount, 0);
    t.weight.assign(static_cast<std::size_t>(dstSize) * maxCount, 0.0f);
    for (std::uint32_t i = 0; i < dstSize; ++i) {
        const auto& list = lists[i];
        for (std::size_t k = 0; k < list.size(); ++k) {
            t.index[i * maxCount + k] = list[k].first;
            t.weight[i * maxCount + k] = static_cast<float>(list[k].second);
        }
        // Padding taps reuse the first index with weight 0.
        for (std::size_t k = list.size(); k < maxCount; ++k) {
            t.index[i * maxCount + k] = list[0].first;
        }
    }
    return t;
}

/// Lowest and highest value of every channel.
struct ChannelRange {
    float min[4];
    float max[4];

    ChannelRange() noexcept {
        std::fill_n(min, 4, std::numeric_limits<float>::max());
        std::fill_n(max, 4, -std::numeric_limits<float>::max());
    }
    void add(const float* rgba, std::size_t pixels) noexcept {
        for (std::size_t i = 0; i < pixels; ++i) {
            for (std::size_t c = 0; c < 4; ++c) {
                min[c] = std::min(min[c], rgba[4 * i + c]);
                max[c] = std::max(max[c], rgba[4 * i + c]);
            }
        }
    }
};

void clampRow(float* p, std::size_t floats, const float* lo, const float* hi) noexcept {
    if (lo == nullptr) {
        return;
    }
    for (std::size_t i = 0; i < floats; i += 4) {
        for (std::size_t c = 0; c < 4; ++c) {
            p[i + c] = std::clamp(p[i + c], lo[c], hi[c]);
        }
    }
}

/// Separable resample of one RGBA float volume (w x h x d) to (w2 x h2 x d2).
/// `lo` / `hi` (optional, 4 floats): per-channel clamp applied to the output, in parallel.
void resampleVolume(const float* src, std::uint32_t w, std::uint32_t h, std::uint32_t d,
                    float* dst, std::uint32_t w2, std::uint32_t h2, std::uint32_t d2,
                    MipFilter filter, MipWrap wrap, const simd::KernelTable& k, IJobSystem* jobs,
                    const float* lo = nullptr, const float* hi = nullptr) {
    const Taps tx = buildTaps(w, w2, filter, wrap);
    const Taps ty = buildTaps(h, h2, filter, wrap);
    const Taps tz = buildTaps(d, d2, filter, wrap);
    // Horizontal: (w, h, d) -> (w2, h, d)
    std::vector<float> horiz(static_cast<std::size_t>(w2) * h * d * 4);
    parallelForRange(jobs, h * d, 16, [&](std::uint32_t b, std::uint32_t e) {
        for (std::uint32_t row = b; row < e; ++row) {
            k.resampleRowRgba(src + static_cast<std::size_t>(row) * w * 4,
                              horiz.data() + static_cast<std::size_t>(row) * w2 * 4, w2,
                              tx.index.data(), tx.weight.data(), tx.count);
        }
    });
    // Vertical: (w2, h, d) -> (w2, h2, d)
    std::vector<float> vert;
    float* vdst = dst;
    if (d2 != d) {
        vert.resize(static_cast<std::size_t>(w2) * h2 * d * 4);
        vdst = vert.data();
    }
    const std::size_t rowFloats = static_cast<std::size_t>(w2) * 4;
    parallelForRange(jobs, h2 * d, 16, [&](std::uint32_t b, std::uint32_t e) {
        std::vector<const float*> rows(ty.count);
        for (std::uint32_t r = b; r < e; ++r) {
            const std::uint32_t z = r / h2;
            const std::uint32_t y = r % h2;
            for (std::uint32_t t = 0; t < ty.count; ++t) {
                rows[t] = horiz.data() + (static_cast<std::size_t>(z) * h + ty.index[y * ty.count + t]) * rowFloats;
            }
            k.weightedSumRows(rows.data(), ty.weight.data() + static_cast<std::size_t>(y) * ty.count, ty.count,
                              vdst + static_cast<std::size_t>(r) * rowFloats, rowFloats);
            if (d2 == d) {
                clampRow(vdst + static_cast<std::size_t>(r) * rowFloats, rowFloats, lo, hi);
            }
        }
    });
    if (d2 == d) {
        return;
    }
    // Depth: (w2, h2, d) -> (w2, h2, d2)
    const std::size_t sliceFloats = rowFloats * h2;
    parallelForRange(jobs, d2, 1, [&](std::uint32_t b, std::uint32_t e) {
        std::vector<const float*> slices(tz.count);
        for (std::uint32_t z = b; z < e; ++z) {
            for (std::uint32_t t = 0; t < tz.count; ++t) {
                slices[t] = vert.data() + static_cast<std::size_t>(tz.index[z * tz.count + t]) * sliceFloats;
            }
            k.weightedSumRows(slices.data(), tz.weight.data() + static_cast<std::size_t>(z) * tz.count, tz.count,
                              dst + static_cast<std::size_t>(z) * sliceFloats, sliceFloats);
            clampRow(dst + static_cast<std::size_t>(z) * sliceFloats, sliceFloats, lo, hi);
        }
    });
}

void normalizeNormals(float* rgba, std::size_t pixels) noexcept {
    for (std::size_t i = 0; i < pixels; ++i) {
        float* p = rgba + 4 * i;
        const float len = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (len > 1e-20f) {
            p[0] /= len;
            p[1] /= len;
            p[2] /= len;
        } else {
            p[0] = 0.0f;
            p[1] = 0.0f;
            p[2] = 1.0f;
        }
    }
}

float coverageScaled(const float* rgba, std::size_t pixels, float cutoff, float scale) noexcept {
    std::size_t covered = 0;
    for (std::size_t i = 0; i < pixels; ++i) {
        const float a = std::min(1.0f, rgba[4 * i + 3] * scale);
        if (a >= cutoff) {
            ++covered;
        }
    }
    return pixels == 0 ? 0.0f : static_cast<float>(covered) / static_cast<float>(pixels);
}

/// Scale factor k in (0, 64] such that coverage(min(1, alpha * k)) is as close as possible to
/// `target`. A whole interval of scales gives the same texel count (all of [cutoff, 64] for a hard
/// 0 / 1 alpha). The smallest would bring opaque parts down to the threshold, where bilinear
/// filtering loses them: 1 is kept when it belongs to the interval, its middle otherwise.
float findCoverageScale(const float* rgba, std::size_t pixels, float cutoff, float target) {
    constexpr float kMaxScale = 64.0f;
    std::vector<float> alpha; // texels that some allowed scale can cover
    alpha.reserve(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        const float a = rgba[4 * i + 3];
        if (a > 0.0f && a * kMaxScale >= cutoff) {
            alpha.push_back(a);
        }
    }
    if (alpha.empty() || !(cutoff > 0.0f) || cutoff > 1.0f) {
        return 1.0f; // no scale changes the coverage
    }
    // `pivot` is the last texel covered when at least `target` of them are. Covering it (and its
    // equals) or not are the two reachable counts around the target.
    const double wanted = static_cast<double>(target) * static_cast<double>(pixels);
    const std::size_t rank = std::clamp<std::size_t>(static_cast<std::size_t>(std::ceil(wanted)), 1, alpha.size()) - 1;
    std::nth_element(alpha.begin(), alpha.begin() + static_cast<std::ptrdiff_t>(rank), alpha.end(), std::greater<>{});
    const float pivot = alpha[rank];
    std::size_t atLeast = 0;
    std::size_t above = 0;
    float next = 0.0f;                                  // largest alpha under the pivot, 0 = none
    float previous = std::numeric_limits<float>::max(); // smallest alpha over the pivot
    for (float a : alpha) {
        if (a >= pivot) {
            ++atLeast;
        }
        if (a > pivot) {
            ++above;
            previous = std::min(previous, a);
        } else if (a < pivot) {
            next = std::max(next, a);
        }
    }
    // Scale that covers `covered` and not `uncovered` (0 = nothing to leave out): 1 when it does,
    // otherwise the one that puts the threshold halfway between both.
    const auto separate = [cutoff](float covered, float uncovered) {
        if (covered >= cutoff && uncovered < cutoff) {
            return 1.0f;
        }
        const float threshold = std::min(covered, uncovered + 0.5f * (covered - uncovered));
        float k = std::min(cutoff / threshold, kMaxScale);
        while (covered * k < cutoff) {
            k = std::nextafter(k, 2.0f * kMaxScale);
        }
        return k;
    };
    if (above == 0) {
        previous = 2.0f * pivot; // covering nothing: any threshold over the pivot
    }
    const double excess = static_cast<double>(atLeast) - wanted;
    const double deficit = wanted - static_cast<double>(above);
    const float with = separate(pivot, next);
    const float without = separate(previous, pivot);
    if (excess != deficit) {
        return excess < deficit ? with : without;
    }
    return std::max(with, 1.0f / with) <= std::max(without, 1.0f / without) ? with : without;
}

/// Toksvig: perceptual roughness rho, dispersion length r in (0, 1].
float toksvigRoughness(float rho, float r, float strength) noexcept {
    const float alpha = std::max(rho * rho, 1e-3f);
    const float alpha2 = alpha * alpha;
    const float s = 2.0f / alpha2 - 2.0f; // Blinn-Phong exponent of the lobe
    const float rr = std::clamp(r, 1e-4f, 1.0f);
    const float sPrime = s * rr / (rr + strength * s * (1.0f - rr));
    const float alpha2Prime = 2.0f / (sPrime + 2.0f);
    const float rhoPrime = std::sqrt(std::sqrt(std::clamp(alpha2Prime, 0.0f, 1.0f)));
    return std::max(rho, rhoPrime);
}

bool isCube(const Image& image) noexcept {
    return image.dimension() == TextureDimension::textureCube ||
           image.dimension() == TextureDimension::textureCubeArray;
}

} // namespace

float mipFilterKernel(MipFilter filter, float x) noexcept {
    return static_cast<float>(kernelD(filter, x));
}

float mipFilterRadius(MipFilter filter) noexcept {
    switch (filter) {
    case MipFilter::box:
        return 0.5f;
    case MipFilter::triangle:
        return 1.0f;
    case MipFilter::kaiser:
    case MipFilter::lanczos3:
        return 3.0f;
    }
    return 1.0f;
}

float measureAlphaCoverage(const float* rgba, std::size_t pixels, float cutoff) noexcept {
    return coverageScaled(rgba, pixels, cutoff, 1.0f);
}

Status resizeImage(const Image& src, std::uint32_t width, std::uint32_t height, MipFilter filter,
                   MipWrap wrap, Image& out, CpuBackend backend) {
    CYTEXYR_TRACE_SCOPE("CyTexyr::resizeImage");
    if (src.format() != PixelFormat::rgba32Float || width == 0 || height == 0) {
        return Status(StatusCode::invalidArgument, "resizeImage needs an rgba32Float source");
    }
    ImageDesc d = src.desc();
    d.dimension = TextureDimension::texture2D;
    d.width = width;
    d.height = height;
    d.depth = 1;
    d.layers = 1;
    d.mipLevels = 1;
    Image result;
    CYTEXYR_RETURN_IF_ERROR(Image::create(d, result));
    const float* source = src.pixelsF();
    const std::size_t floats = static_cast<std::size_t>(src.width()) * src.height() * 4;
    std::vector<float> finite;
    if (!detail::allSummable(source, floats)) {
        finite.assign(source, source + floats);
        detail::makeFinite(finite.data(), floats);
        source = finite.data();
    }
    ChannelRange range; // like a mip: no ringing outside of the source values
    range.add(source, floats / 4);
    resampleVolume(source, src.width(), src.height(), 1, result.pixelsF(), width, height, 1,
                   filter, wrap, simd::kernels(backend), nullptr, range.min, range.max);
    out = std::move(result);
    return Status::success();
}

Status generateMipmaps(Image& image, const MipSettings& settings) {
    CYTEXYR_TRACE_SCOPE("CyTexyr::generateMipmaps");
    if (image.format() != PixelFormat::rgba32Float) {
        return Status(StatusCode::invalidArgument, "generateMipmaps requires an rgba32Float image");
    }
    const ImageDesc base = image.desc();
    const std::uint32_t full = fullMipCount(base.width, base.height, base.depth);
    const std::uint32_t levels = settings.maxLevels == 0 ? full : std::min(full, settings.maxLevels);
    image.resizeMips(levels);
    if (levels == 1) {
        return Status::success();
    }
    const bool normalMap = settings.normalMap || base.usage == TextureUsage::normalMap;
    const bool srgb = !normalMap && transferFunctionOf(base.colorSpace) == TransferFunction::srgb &&
                      base.colorSpace != ColorSpace::data;
    const simd::KernelTable& k = simd::kernels(settings.backend);
    const bool cube = isCube(image);

    // Toksvig dispersion chain (box-averaged unit normals, unnormalized), shared by all layers.
    std::vector<std::vector<float>> dispersion;
    if (settings.toksvigNormalMap != nullptr) {
        const Image& nm = *settings.toksvigNormalMap;
        if (nm.width() != base.width || nm.height() != base.height || nm.empty() ||
            isCompressedFormat(nm.format())) {
            return Status(StatusCode::invalidArgument,
                          "Toksvig normal map must match the roughness image size");
        }
        if (settings.roughnessChannel > 3) {
            return Status(StatusCode::invalidArgument, "invalid roughness channel");
        }
        Image n0;
        CYTEXYR_RETURN_IF_ERROR(toRgba32f(nm, n0));
        const std::size_t px0 = static_cast<std::size_t>(base.width) * base.height;
        dispersion.resize(levels);
        dispersion[0].assign(n0.pixelsF(), n0.pixelsF() + px0 * 4);
        if (settings.toksvigNormalsUnorm) {
            for (std::size_t i = 0; i < px0; ++i) {
                for (int c = 0; c < 3; ++c) {
                    float& v = dispersion[0][4 * i + static_cast<std::size_t>(c)];
                    v = v * 2.0f - 1.0f;
                }
            }
        }
        detail::makeFinite(dispersion[0].data(), px0 * 4);
        normalizeNormals(dispersion[0].data(), px0);
        for (std::uint32_t m = 1; m < levels; ++m) {
            const Extent3D a = image.mipExtent(m - 1);
            const Extent3D b = image.mipExtent(m);
            dispersion[m].resize(static_cast<std::size_t>(b.width) * b.height * 4);
            resampleVolume(dispersion[m - 1].data(), a.width, a.height, 1, dispersion[m].data(), b.width,
                           b.height, 1, MipFilter::box, settings.wrap, k, settings.jobs);
        }
    }

    // Linear working copy of the whole chain.
    Image work = image;
    ChannelRange range;
    std::vector<float> coverageTarget(base.layers, 0.0f);
    for (std::uint32_t layer = 0; layer < base.layers; ++layer) {
        float* p = work.pixelsF(layer, 0);
        const std::size_t px = work.data(layer, 0).size() / 16;
        if (srgb) {
            detail::makeFinite(p, px * 4); // the kernels expect finite values
            k.decodeSrgbRgba(p, px);
        }
        if (normalMap && settings.normalsUnorm) {
            for (std::size_t i = 0; i < px; ++i) {
                for (int c = 0; c < 3; ++c) {
                    p[4 * i + static_cast<std::size_t>(c)] = p[4 * i + static_cast<std::size_t>(c)] * 2.0f - 1.0f;
                }
            }
        }
        detail::makeFinite(p, px * 4);
        if (normalMap) {
            normalizeNormals(p, px);
        }
        range.add(p, px);
        if (settings.preserveAlphaCoverage) {
            coverageTarget[layer] = measureAlphaCoverage(p, px, settings.alphaCutoff);
        }
    }
    float lo[4];
    float hi[4];
    for (int c = 0; c < 4; ++c) {
        switch (settings.clamp) {
        case ValueClamp::automatic:
            lo[c] = range.min[c];
            hi[c] = range.max[c];
            break;
        case ValueClamp::zeroToOne:
            lo[c] = 0.0f;
            hi[c] = 1.0f;
            break;
        case ValueClamp::nonNegative:
            lo[c] = 0.0f;
            hi[c] = std::numeric_limits<float>::max();
            break;
        case ValueClamp::none:
        default:
            lo[c] = -std::numeric_limits<float>::max();
            hi[c] = std::numeric_limits<float>::max();
            break;
        }
    }

    for (std::uint32_t m = 1; m < levels; ++m) {
        const Extent3D a = image.mipExtent(m - 1);
        const Extent3D b = image.mipExtent(m);
        const std::size_t px = static_cast<std::size_t>(b.width) * b.height * b.depth;
        for (std::uint32_t layer = 0; layer < base.layers; ++layer) {
            float* dst = work.pixelsF(layer, m);
            resampleVolume(work.pixelsF(layer, m - 1), a.width, a.height, a.depth, dst, b.width,
                           b.height, b.depth, settings.filter, settings.wrap, k, settings.jobs,
                           normalMap ? nullptr : lo, normalMap ? nullptr : hi);
            if (normalMap) {
                normalizeNormals(dst, px);
            }
        }
        if (cube && settings.cubemapEdgeFix) {
            CYTEXYR_RETURN_IF_ERROR(fixCubemapEdges(work, m));
            if (normalMap) {
                for (std::uint32_t layer = 0; layer < base.layers; ++layer) {
                    normalizeNormals(work.pixelsF(layer, m), px);
                }
            }
        }
        // Output stage: derived from the linear chain, never fed back into it.
        for (std::uint32_t layer = 0; layer < base.layers; ++layer) {
            float* out = image.pixelsF(layer, m);
            std::memcpy(out, work.pixelsF(layer, m), px * 16);
            if (settings.preserveAlphaCoverage) {
                const float scale = findCoverageScale(out, px, settings.alphaCutoff, coverageTarget[layer]);
                for (std::size_t i = 0; i < px; ++i) {
                    out[4 * i + 3] = std::min(1.0f, out[4 * i + 3] * scale);
                }
            }
            if (!dispersion.empty()) {
                const float* nrm = dispersion[m].data();
                const std::size_t c = settings.roughnessChannel;
                const std::size_t sliceTexels = static_cast<std::size_t>(b.width) * b.height;
                for (std::size_t i = 0; i < px; ++i) {
                    const float* n = nrm + 4 * (i % sliceTexels);
                    const float r = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    out[4 * i + c] = toksvigRoughness(out[4 * i + c], r, settings.toksvigStrength);
                }
            }
            if (normalMap && settings.normalsUnorm) {
                for (std::size_t i = 0; i < px; ++i) {
                    for (int c = 0; c < 3; ++c) {
                        float& v = out[4 * i + static_cast<std::size_t>(c)];
                        v = v * 0.5f + 0.5f;
                    }
                }
            }
            if (srgb) {
                k.encodeSrgbRgba(out, px);
            }
        }
    }
    return Status::success();
}

} // namespace cytexyr
