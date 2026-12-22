// Jalon 2: mip generation in strict linear light (Box / Triangle / Kaiser / Lanczos3), normal-map
// renormalization, Toksvig roughness anti-aliasing, alpha-test coverage preservation, cubemap seams,
// volumes / arrays, SIMD parity and thread-count determinism.

#include "cytexyr/CyTexyr.h"
#include "TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

using namespace cytexyr;

namespace {

const MipFilter kFilters[] = {MipFilter::box, MipFilter::triangle, MipFilter::kaiser, MipFilter::lanczos3};
const char* filterName(MipFilter f) {
    switch (f) {
    case MipFilter::box:
        return "box";
    case MipFilter::triangle:
        return "triangle";
    case MipFilter::kaiser:
        return "kaiser";
    case MipFilter::lanczos3:
        return "lanczos3";
    }
    return "?";
}

Image makeImage(std::uint32_t w, std::uint32_t h, ColorSpace cs, TextureUsage usage = TextureUsage::generic,
                TextureDimension dim = TextureDimension::texture2D, std::uint32_t layers = 1,
                std::uint32_t depth = 1) {
    ImageDesc d;
    d.dimension = dim;
    d.format = PixelFormat::rgba32Float;
    d.width = w;
    d.height = h;
    d.depth = depth;
    d.layers = layers;
    d.colorSpace = cs;
    d.usage = usage;
    return Image(d);
}

void fillRandom(Image& img, std::uint32_t seed, float lo = 0.0f, float hi = 1.0f) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> dist(lo, hi);
    for (std::uint32_t l = 0; l < img.layers(); ++l) {
        float* p = img.pixelsF(l, 0);
        const std::size_t n = img.data(l, 0).size() / 4;
        for (std::size_t i = 0; i < n; ++i) {
            p[i] = dist(rng);
        }
    }
}

void channelMeans(const Image& img, std::uint32_t layer, std::uint32_t mip, double out[4]) {
    const float* p = img.pixelsF(layer, mip);
    const std::size_t n = img.data(layer, mip).size() / 16;
    double s[4] = {0, 0, 0, 0};
    for (std::size_t i = 0; i < n; ++i) {
        for (int c = 0; c < 4; ++c) {
            s[c] += p[4 * i + static_cast<std::size_t>(c)];
        }
    }
    for (int c = 0; c < 4; ++c) {
        out[c] = s[c] / static_cast<double>(n);
    }
}

bool allFinite(const Image& img) {
    for (std::uint32_t l = 0; l < img.layers(); ++l) {
        for (std::uint32_t m = 0; m < img.mipLevels(); ++m) {
            const float* p = img.pixelsF(l, m);
            for (std::size_t i = 0; i < img.data(l, m).size() / 4; ++i) {
                if (!std::isfinite(p[i])) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool sameBytes(const Image& a, const Image& b) {
    if (!(a.desc() == b.desc())) {
        return false;
    }
    for (std::uint32_t l = 0; l < a.layers(); ++l) {
        for (std::uint32_t m = 0; m < a.mipLevels(); ++m) {
            if (std::memcmp(a.data(l, m).data(), b.data(l, m).data(), a.data(l, m).size()) != 0) {
                return false;
            }
        }
    }
    return true;
}

void testKernels() {
    for (MipFilter f : kFilters) {
        CYTEXYR_CHECK_NEAR(mipFilterKernel(f, 0.0f), 1.0, 1e-6);
        CYTEXYR_CHECK(mipFilterKernel(f, mipFilterRadius(f) + 0.01f) == 0.0f);
    }
    CYTEXYR_CHECK_NEAR(mipFilterKernel(MipFilter::triangle, 0.25f), 0.75, 1e-6);
    CYTEXYR_CHECK(mipFilterKernel(MipFilter::kaiser, 1.0f) < 1e-6f); // sinc zero crossing
    CYTEXYR_CHECK(mipFilterKernel(MipFilter::lanczos3, 1.5f) < 0.0f); // negative lobe
}

void testMeanConservation() {
    Image src = makeImage(256, 128, ColorSpace::data);
    fillRandom(src, 11);
    for (MipFilter f : kFilters) {
        for (MipWrap wrap : {MipWrap::wrap, MipWrap::clamp}) {
            Image img = src;
            MipSettings s;
            s.filter = f;
            s.wrap = wrap;
            s.clamp = ValueClamp::none;
            CYTEXYR_CHECK(generateMipmaps(img, s).ok());
            CYTEXYR_CHECK(img.mipLevels() == 9);
            CYTEXYR_CHECK(img.mipExtent(8).width == 1 && img.mipExtent(8).height == 1);
            double m0[4];
            channelMeans(img, 0, 0, m0);
            double worst = 0.0;
            for (std::uint32_t m = 1; m < img.mipLevels(); ++m) {
                double mm[4];
                channelMeans(img, 0, m, mm);
                for (int c = 0; c < 4; ++c) {
                    worst = std::max(worst, std::fabs(mm[c] - m0[c]) / m0[c]);
                }
            }
            // Wrap mode conserves the mean exactly (up to float rounding); clamp mode only
            // re-weights the borders.
            const double tol = wrap == MipWrap::wrap ? 2e-5 : (f == MipFilter::box ? 2e-5 : 2e-2);
            CYTEXYR_CHECK(worst < tol);
            if (worst >= tol) {
                std::fprintf(stderr, "  mean drift %s wrap=%d: %.3e\n", filterName(f), int(wrap), worst);
            }
        }
    }
    // Box mip is the exact 2x2 average.
    Image img = src;
    MipSettings box;
    box.filter = MipFilter::box;
    box.maxLevels = 2;
    CYTEXYR_CHECK(generateMipmaps(img, box).ok());
    CYTEXYR_CHECK(img.mipLevels() == 2);
    const float* p0 = img.pixelsF(0, 0);
    const float expected = (p0[0] + p0[4] + p0[256 * 4] + p0[256 * 4 + 4]) * 0.25f;
    CYTEXYR_CHECK_NEAR(img.pixelsF(0, 1)[0], expected, 1e-6);
}

void testLinearLight() {
    // sRGB-encoded black/white checkerboard: a correct (linear-light) mip is 50% linear grey,
    // i.e. 0.7354 encoded - never the darkened 0.5 of a gamma-space average.
    Image img = makeImage(64, 64, ColorSpace::srgb, TextureUsage::albedo);
    float* p = img.pixelsF();
    for (std::uint32_t y = 0; y < 64; ++y) {
        for (std::uint32_t x = 0; x < 64; ++x) {
            const float v = ((x + y) & 1u) != 0u ? 1.0f : 0.0f;
            float* q = p + (static_cast<std::size_t>(y) * 64 + x) * 4;
            q[0] = q[1] = q[2] = v;
            q[3] = 1.0f;
        }
    }
    for (MipFilter f : kFilters) {
        Image m = img;
        MipSettings s;
        s.filter = f;
        s.wrap = MipWrap::wrap;
        CYTEXYR_CHECK(generateMipmaps(m, s).ok());
        CYTEXYR_CHECK(m.colorSpace() == ColorSpace::srgb);
        for (std::uint32_t level = 1; level < m.mipLevels(); ++level) {
            double mean[4];
            channelMeans(m, 0, level, mean);
            // Every texel of the mip is ~0.7354 encoded.
            CYTEXYR_CHECK_NEAR(mean[0], linearToSrgbReference(0.5f), 2e-3);
            CYTEXYR_CHECK_NEAR(mean[3], 1.0, 1e-6);
        }
    }
    // Mip 0 is untouched.
    Image m = img;
    CYTEXYR_CHECK(generateMipmaps(m).ok());
    CYTEXYR_CHECK(std::memcmp(m.pixelsF(), img.pixelsF(), img.data().size()) == 0);
}

void testNpotAndRanges() {
    Image img = makeImage(37, 19, ColorSpace::linear);
    fillRandom(img, 3);
    MipSettings s;
    s.filter = MipFilter::lanczos3;
    CYTEXYR_CHECK(generateMipmaps(img, s).ok());
    const std::uint32_t expectW[] = {37, 18, 9, 4, 2, 1};
    const std::uint32_t expectH[] = {19, 9, 4, 2, 1, 1};
    CYTEXYR_CHECK(img.mipLevels() == 6);
    for (std::uint32_t m = 0; m < 6; ++m) {
        CYTEXYR_CHECK(img.mipExtent(m).width == expectW[m] && img.mipExtent(m).height == expectH[m]);
    }
    CYTEXYR_CHECK(allFinite(img));
    // Automatic clamp: Lanczos ringing never leaves the source range [0, 1).
    bool inRange = true;
    for (std::uint32_t m = 1; m < img.mipLevels(); ++m) {
        for (std::size_t i = 0; i < img.data(0, m).size() / 4; ++i) {
            const float v = img.pixelsF(0, m)[i];
            inRange = inRange && v >= 0.0f && v <= 1.0f;
        }
    }
    CYTEXYR_CHECK(inRange);
    // maxLevels and wrong formats.
    Image few = makeImage(64, 64, ColorSpace::linear);
    MipSettings three;
    three.maxLevels = 3;
    CYTEXYR_CHECK(generateMipmaps(few, three).ok() && few.mipLevels() == 3);
    ImageDesc d8;
    d8.width = d8.height = 8;
    Image u8(d8);
    CYTEXYR_CHECK(generateMipmaps(u8).code() == StatusCode::invalidArgument);
}

void testNormalMaps() {
    Image nm = makeImage(128, 128, ColorSpace::data, TextureUsage::normalMap);
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    float* p = nm.pixelsF();
    for (std::size_t i = 0; i < 128 * 128; ++i) {
        float x = dist(rng) * 0.8f;
        float y = dist(rng) * 0.8f;
        float z = std::sqrt(std::max(0.05f, 1.0f - x * x - y * y));
        const float len = std::sqrt(x * x + y * y + z * z);
        p[4 * i + 0] = x / len * 0.5f + 0.5f;
        p[4 * i + 1] = y / len * 0.5f + 0.5f;
        p[4 * i + 2] = z / len * 0.5f + 0.5f;
        p[4 * i + 3] = 1.0f;
    }
    for (MipFilter f : kFilters) {
        Image m = nm;
        MipSettings s;
        s.filter = f;
        CYTEXYR_CHECK(generateMipmaps(m, s).ok());
        double worst = 0.0;
        for (std::uint32_t level = 1; level < m.mipLevels(); ++level) {
            const float* q = m.pixelsF(0, level);
            for (std::size_t i = 0; i < m.data(0, level).size() / 16; ++i) {
                const double x = q[4 * i] * 2.0 - 1.0;
                const double y = q[4 * i + 1] * 2.0 - 1.0;
                const double z = q[4 * i + 2] * 2.0 - 1.0;
                worst = std::max(worst, std::fabs(std::sqrt(x * x + y * y + z * z) - 1.0));
            }
        }
        CYTEXYR_CHECK(worst < 1e-5);
        if (worst >= 1e-5) {
            std::fprintf(stderr, "  normal length error %s: %.3e\n", filterName(f), worst);
        }
    }
}

void testToksvig() {
    const std::uint32_t n = 64;
    Image flat = makeImage(n, n, ColorSpace::data, TextureUsage::normalMap);
    Image bumpy = makeImage(n, n, ColorSpace::data, TextureUsage::normalMap);
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            float* f = flat.pixelsF() + (static_cast<std::size_t>(y) * n + x) * 4;
            f[0] = 0.5f;
            f[1] = 0.5f;
            f[2] = 1.0f;
            f[3] = 1.0f;
            // High-frequency +-45 degree tilts.
            const float sx = ((x + y) & 1u) != 0u ? 0.70710678f : -0.70710678f;
            float* b = bumpy.pixelsF() + (static_cast<std::size_t>(y) * n + x) * 4;
            b[0] = sx * 0.5f + 0.5f;
            b[1] = 0.5f;
            b[2] = 0.70710678f * 0.5f + 0.5f;
            b[3] = 1.0f;
        }
    }
    Image orm = makeImage(n, n, ColorSpace::data, TextureUsage::ormMetallicRoughness);
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
        orm.pixelsF()[4 * i + 0] = 0.8f;  // AO
        orm.pixelsF()[4 * i + 1] = 0.3f;  // roughness
        orm.pixelsF()[4 * i + 2] = 0.25f; // metallic
        orm.pixelsF()[4 * i + 3] = 1.0f;
    }
    MipSettings s;
    s.filter = MipFilter::kaiser;
    s.toksvigNormalMap = &flat;
    s.roughnessChannel = 1;
    Image ormFlat = orm;
    CYTEXYR_CHECK(generateMipmaps(ormFlat, s).ok());
    double flatWorst = 0.0;
    for (std::uint32_t m = 1; m < ormFlat.mipLevels(); ++m) {
        double mean[4];
        channelMeans(ormFlat, 0, m, mean);
        flatWorst = std::max(flatWorst, std::fabs(mean[1] - 0.3));
    }
    CYTEXYR_CHECK(flatWorst < 1e-4);

    s.toksvigNormalMap = &bumpy;
    Image ormBumpy = orm;
    CYTEXYR_CHECK(generateMipmaps(ormBumpy, s).ok());
    double previous = 0.3;
    bool monotonic = true;
    for (std::uint32_t m = 1; m < ormBumpy.mipLevels(); ++m) {
        double mean[4];
        channelMeans(ormBumpy, 0, m, mean);
        monotonic = monotonic && mean[1] + 1e-6 >= previous && mean[1] <= 1.0;
        previous = mean[1];
        CYTEXYR_CHECK_NEAR(mean[0], 0.8, 1e-5);  // AO untouched by Toksvig
        CYTEXYR_CHECK_NEAR(mean[2], 0.25, 1e-5); // metallic untouched
        if (m == 1) {
            std::printf("  toksvig: roughness 0.30 -> %.3f at mip 1 (normal dispersion r = 0.707)\n", mean[1]);
            CYTEXYR_CHECK(mean[1] > 0.55);
        }
    }
    CYTEXYR_CHECK(monotonic);
    // Strength 0 disables the adjustment.
    s.toksvigStrength = 0.0f;
    Image ormOff = orm;
    CYTEXYR_CHECK(generateMipmaps(ormOff, s).ok());
    double mean[4];
    channelMeans(ormOff, 0, 1, mean);
    CYTEXYR_CHECK_NEAR(mean[1], 0.3, 1e-4);
    // Size mismatch is rejected.
    Image small = makeImage(32, 32, ColorSpace::data, TextureUsage::normalMap);
    s.toksvigNormalMap = &small;
    Image ormBad = orm;
    CYTEXYR_CHECK(!generateMipmaps(ormBad, s).ok());
}

/// Fraction of the surface that passes the alpha test on screen: bilinear lookups, 4x4 per texel.
float visibleCoverage(const Image& img, std::uint32_t mip, float cutoff) {
    const Extent3D e = img.mipExtent(mip);
    const float* p = img.pixelsF(0, mip);
    const auto alpha = [&](long long x, long long y) {
        const auto cx = static_cast<std::size_t>(std::clamp<long long>(x, 0, e.width - 1));
        const auto cy = static_cast<std::size_t>(std::clamp<long long>(y, 0, e.height - 1));
        return p[(cy * e.width + cx) * 4 + 3];
    };
    std::size_t covered = 0;
    for (std::uint32_t y = 0; y < e.height * 4; ++y) {
        for (std::uint32_t x = 0; x < e.width * 4; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) / 4.0f - 0.5f;
            const float fy = (static_cast<float>(y) + 0.5f) / 4.0f - 0.5f;
            const auto x0 = static_cast<long long>(std::floor(fx));
            const auto y0 = static_cast<long long>(std::floor(fy));
            const float tx = fx - static_cast<float>(x0);
            const float ty = fy - static_cast<float>(y0);
            const float top = alpha(x0, y0) * (1.0f - tx) + alpha(x0 + 1, y0) * tx;
            const float bottom = alpha(x0, y0 + 1) * (1.0f - tx) + alpha(x0 + 1, y0 + 1) * tx;
            covered += top * (1.0f - ty) + bottom * ty >= cutoff ? 1u : 0u;
        }
    }
    return static_cast<float>(covered) / static_cast<float>(static_cast<std::size_t>(e.width) * e.height * 16);
}

// Several alpha scales give the wanted texel count; the one kept must not thin the opaque parts.
// The smallest (cutoff / 1) put them right at the threshold, where bilinear filtering fails.
void testAlphaCoverageKeepsShape() {
    const std::uint32_t n = 256;
    MipSettings keep;
    keep.preserveAlphaCoverage = true;
    for (float cutoff : {0.25f, 0.5f, 0.75f}) {
        keep.alphaCutoff = cutoff;
        Image opaque = makeImage(n, n, ColorSpace::srgb, TextureUsage::albedo);
        Image stripes = opaque;
        for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
            opaque.pixelsF()[4 * i + 3] = 1.0f;
            stripes.pixelsF()[4 * i + 3] = ((i % n) / 16) % 2 == 0 ? 1.0f : 0.0f;
        }
        CYTEXYR_CHECK(generateMipmaps(opaque, keep).ok());
        bool stillOpaque = true;
        for (std::uint32_t m = 1; m < opaque.mipLevels(); ++m) {
            for (std::size_t i = 0; i < opaque.data(0, m).size() / 16; ++i) {
                stillOpaque = stillOpaque && std::fabs(opaque.pixelsF(0, m)[4 * i + 3] - 1.0f) < 1e-5f;
            }
        }
        CYTEXYR_CHECK(stillOpaque);
        Image plain = stripes;
        MipSettings without;
        CYTEXYR_CHECK(generateMipmaps(plain, without).ok());
        CYTEXYR_CHECK(generateMipmaps(stripes, keep).ok());
        const double wanted = visibleCoverage(stripes, 0, cutoff);
        for (std::uint32_t m = 1; m <= 2; ++m) {
            // Hard edges filtered at another cutoff than 0.5 move by themselves, option or not.
            const double seen = visibleCoverage(stripes, m, cutoff);
            const double usual = visibleCoverage(plain, m, cutoff);
            std::printf("  stripes, cutoff %.2f, mip %u: visible coverage %.3f (mip 0 %.3f, plain %.3f)\n",
                        static_cast<double>(cutoff), m, seen, wanted, usual);
            CYTEXYR_CHECK(std::fabs(seen - wanted) <= std::fabs(usual - wanted) + 1e-6);
            CYTEXYR_CHECK(cutoff != 0.5f || std::fabs(seen - wanted) < 0.01);
        }
    }
    // Leaves that average under the cutoff (3 texels of 4 at 0.6 -> 0.45): once raised, they must not
    // sit right at the threshold either. The closest reachable coverage is the whole leaf, 50 %.
    Image leaf = makeImage(n, n, ColorSpace::srgb, TextureUsage::albedo);
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
        const std::size_t x = i % n;
        const std::size_t y = i / n;
        leaf.pixelsF()[4 * i + 3] = (x / 16) % 2 == 0 && (x % 2 == 0 || y % 2 == 0) ? 0.6f : 0.0f;
    }
    keep.alphaCutoff = 0.5f;
    keep.filter = MipFilter::box;
    CYTEXYR_CHECK(generateMipmaps(leaf, keep).ok());
    for (std::uint32_t m = 1; m <= 3; ++m) {
        CYTEXYR_CHECK_NEAR(visibleCoverage(leaf, m, 0.5f), 0.5, 0.01);
    }
    keep.filter = MipFilter::kaiser;
    // Alpha that has to be lowered or raised: the texel count is matched as closely as it can be.
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    for (float power : {0.4f, 1.0f, 3.0f}) {
        Image noise = makeImage(n, n, ColorSpace::srgb, TextureUsage::albedo);
        for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
            noise.pixelsF()[4 * i + 3] = std::pow(uni(rng), power);
        }
        keep.alphaCutoff = 0.6f;
        const float wanted = measureAlphaCoverage(noise.pixelsF(), static_cast<std::size_t>(n) * n, 0.6f);
        CYTEXYR_CHECK(generateMipmaps(noise, keep).ok());
        for (std::uint32_t m = 1; m <= 4; ++m) {
            const std::size_t px = noise.data(0, m).size() / 16;
            CYTEXYR_CHECK_NEAR(measureAlphaCoverage(noise.pixelsF(0, m), px, 0.6f), wanted, 1.0 / static_cast<double>(px));
        }
    }
}

void testAlphaCoverage() {
    // Foliage-like mask: multi-scale value noise thresholded to hard 0/1 alpha (~20% coverage).
    const std::uint32_t n = 256;
    Image leaves = makeImage(n, n, ColorSpace::srgb, TextureUsage::albedo);
    std::mt19937 rng(17);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    const auto lattice = [&](std::uint32_t cells) {
        std::vector<float> g(static_cast<std::size_t>(cells + 1) * (cells + 1));
        for (float& v : g) {
            v = uni(rng);
        }
        return g;
    };
    const std::vector<float> coarse = lattice(8);
    const std::vector<float> medium = lattice(32);
    const std::vector<float> fine = lattice(128);
    const auto sample = [&](const std::vector<float>& g, std::uint32_t cells, float u, float v) {
        const float fx = u * static_cast<float>(cells);
        const float fy = v * static_cast<float>(cells);
        const auto x0 = std::min(static_cast<std::uint32_t>(fx), cells - 1);
        const auto y0 = std::min(static_cast<std::uint32_t>(fy), cells - 1);
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        const auto at = [&](std::uint32_t x, std::uint32_t y) { return g[static_cast<std::size_t>(y) * (cells + 1) + x]; };
        const float a = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * tx;
        const float b = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * tx;
        return a + (b - a) * ty;
    };
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            float* q = leaves.pixelsF() + (static_cast<std::size_t>(y) * n + x) * 4;
            q[0] = 0.2f;
            q[1] = 0.6f;
            q[2] = 0.1f;
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(n);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(n);
            const float noise = 0.5f * sample(coarse, 8, u, v) + 0.3f * sample(medium, 32, u, v) +
                                0.2f * sample(fine, 128, u, v);
            q[3] = noise > 0.56f ? 1.0f : 0.0f;
        }
    }
    const float cutoff = 0.5f;
    const float c0 = measureAlphaCoverage(leaves.pixelsF(), static_cast<std::size_t>(n) * n, cutoff);
    MipSettings plain;
    plain.filter = MipFilter::kaiser;
    Image noFix = leaves;
    CYTEXYR_CHECK(generateMipmaps(noFix, plain).ok());
    MipSettings keep = plain;
    keep.preserveAlphaCoverage = true;
    keep.alphaCutoff = cutoff;
    Image fixed = leaves;
    CYTEXYR_CHECK(generateMipmaps(fixed, keep).ok());
    double worstPlain = 0.0;
    double worstFixed = 0.0;
    const float v0 = visibleCoverage(leaves, 0, cutoff);
    for (std::uint32_t m = 1; m < fixed.mipLevels(); ++m) {
        const Extent3D e = fixed.mipExtent(m);
        if (e.width < 8) {
            break;
        }
        const std::size_t px = static_cast<std::size_t>(e.width) * e.height;
        const float cp = measureAlphaCoverage(noFix.pixelsF(0, m), px, cutoff);
        const float cf = measureAlphaCoverage(fixed.pixelsF(0, m), px, cutoff);
        worstPlain = std::max(worstPlain, static_cast<double>(std::fabs(cp - c0)));
        worstFixed = std::max(worstFixed, static_cast<double>(std::fabs(cf - c0)));
        const double vp = std::fabs(visibleCoverage(noFix, m, cutoff) - v0);
        const double vf = std::fabs(visibleCoverage(fixed, m, cutoff) - v0);
        std::printf("  mip %u: visible coverage drift plain %.3f, preserved %.3f\n", m, vp, vf);
        CYTEXYR_CHECK(vf <= vp);
    }
    std::printf("  alpha coverage %.3f: max drift plain %.3f, preserved %.4f\n", c0, worstPlain, worstFixed);
    CYTEXYR_CHECK(worstPlain > 0.05);
    CYTEXYR_CHECK(worstFixed < 0.02);
}

void checkCubeSeams(const Image& cube, std::uint32_t mip, int& errors) {
    const std::uint32_t n = cube.mipExtent(mip).width;
    if (n < 2) {
        return;
    }
    for (std::uint32_t f = 0; f < 6; ++f) {
        for (std::uint32_t i = 0; i < n; ++i) {
            CubeFace nf{};
            float ns = 0;
            float nt = 0;
            directionToCubeFace(cubeFaceToDirection(static_cast<CubeFace>(f), 1.0f + 0.25f / n, (i + 0.5f) / n), nf, ns, nt);
            const auto nx = static_cast<std::uint32_t>(std::clamp(static_cast<int>(ns * n), 0, int(n) - 1));
            const auto ny = static_cast<std::uint32_t>(std::clamp(static_cast<int>(nt * n), 0, int(n) - 1));
            const float* a = cube.pixelsF(f, mip) + (static_cast<std::size_t>(i) * n + (n - 1)) * 4;
            const float* b = cube.pixelsF(static_cast<std::uint32_t>(nf), mip) + (static_cast<std::size_t>(ny) * n + nx) * 4;
            if (std::memcmp(a, b, 16) != 0) {
                ++errors;
            }
        }
    }
}

void testCubemapMips() {
    Image cube = makeImage(32, 32, ColorSpace::linear, TextureUsage::hdrEnvironment,
                           TextureDimension::textureCube, 6);
    fillRandom(cube, 21, 0.0f, 8.0f);
    MipSettings s;
    s.filter = MipFilter::kaiser;
    Image fixed = cube;
    CYTEXYR_CHECK(generateMipmaps(fixed, s).ok());
    CYTEXYR_CHECK(fixed.mipLevels() == 6);
    int errors = 0;
    for (std::uint32_t m = 1; m < fixed.mipLevels(); ++m) {
        checkCubeSeams(fixed, m, errors);
    }
    CYTEXYR_CHECK(errors == 0);
    s.cubemapEdgeFix = false;
    Image raw = cube;
    CYTEXYR_CHECK(generateMipmaps(raw, s).ok());
    int rawErrors = 0;
    checkCubeSeams(raw, 1, rawErrors);
    CYTEXYR_CHECK(rawErrors > 0); // without the fix, seams do differ
    // 1x1 mip of a cube: all faces identical after the fix.
    const std::uint32_t last = fixed.mipLevels() - 1;
    CYTEXYR_CHECK(std::memcmp(fixed.pixelsF(0, last), fixed.pixelsF(5, last), 16) == 0);
}

void testVolumesAndArrays() {
    Image vol = makeImage(16, 8, ColorSpace::data, TextureUsage::lut3D, TextureDimension::texture3D, 1, 4);
    fillRandom(vol, 8);
    MipSettings s;
    s.filter = MipFilter::box;
    s.clamp = ValueClamp::none;
    CYTEXYR_CHECK(generateMipmaps(vol, s).ok());
    CYTEXYR_CHECK(vol.mipLevels() == 5);
    CYTEXYR_CHECK(vol.mipExtent(1) == (Extent3D{8, 4, 2}));
    CYTEXYR_CHECK(vol.mipExtent(2) == (Extent3D{4, 2, 1}));
    CYTEXYR_CHECK(vol.mipExtent(4) == (Extent3D{1, 1, 1}));
    double m0[4];
    double m4[4];
    channelMeans(vol, 0, 0, m0);
    channelMeans(vol, 0, 4, m4);
    for (int c = 0; c < 4; ++c) {
        CYTEXYR_CHECK_NEAR(m4[c], m0[c], 1e-5);
    }

    Image arr = makeImage(32, 16, ColorSpace::data, TextureUsage::generic, TextureDimension::texture2DArray, 3);
    fillRandom(arr, 2);
    float* l1 = arr.pixelsF(1, 0);
    for (std::size_t i = 0; i < 32 * 16 * 4; ++i) {
        l1[i] = 0.25f;
    }
    CYTEXYR_CHECK(generateMipmaps(arr, MipSettings{}).ok());
    bool constant = true;
    for (std::uint32_t m = 0; m < arr.mipLevels(); ++m) {
        for (std::size_t i = 0; i < arr.data(1, m).size() / 4; ++i) {
            constant = constant && std::fabs(arr.pixelsF(1, m)[i] - 0.25f) < 1e-6f;
        }
    }
    CYTEXYR_CHECK(constant);
}

void testDeterminismAndParity() {
    Image src = makeImage(97, 61, ColorSpace::srgb, TextureUsage::albedo);
    fillRandom(src, 99);
    MipSettings s;
    s.filter = MipFilter::kaiser;
    s.preserveAlphaCoverage = true;
    s.backend = CpuBackend::scalar;
    Image ref = src;
    CYTEXYR_CHECK(generateMipmaps(ref, s).ok());
    for (CpuBackend b : {CpuBackend::sse2, CpuBackend::avx2, CpuBackend::avx512, CpuBackend::neon, CpuBackend::sve}) {
        if (!isBackendAvailable(b)) {
            continue;
        }
        Image img = src;
        MipSettings sb = s;
        sb.backend = b;
        CYTEXYR_CHECK(generateMipmaps(img, sb).ok());
        const bool same = sameBytes(ref, img);
        CYTEXYR_CHECK(same);
        std::printf("  mip chain %s vs scalar: %s\n", backendName(b), same ? "bit-exact" : "DIFFERENT");
    }
    ThreadPoolJobSystem pool(8);
    Image mt = src;
    MipSettings smt = s;
    smt.jobs = &pool;
    CYTEXYR_CHECK(generateMipmaps(mt, smt).ok());
    CYTEXYR_CHECK(sameBytes(ref, mt));
}

void testResize() {
    Image src = makeImage(64, 32, ColorSpace::linear);
    for (std::size_t i = 0; i < 64 * 32 * 4; ++i) {
        src.pixelsF()[i] = 0.625f;
    }
    Image up;
    CYTEXYR_CHECK(resizeImage(src, 100, 77, MipFilter::lanczos3, MipWrap::clamp, up).ok());
    bool constant = true;
    for (std::size_t i = 0; i < 100 * 77 * 4; ++i) {
        constant = constant && std::fabs(up.pixelsF()[i] - 0.625f) < 1e-5f;
    }
    CYTEXYR_CHECK(constant);
    fillRandom(src, 4);
    Image down;
    CYTEXYR_CHECK(resizeImage(src, 16, 8, MipFilter::box, MipWrap::clamp, down).ok());
    double sum = 0.0;
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 4; ++x) {
            sum += src.pixelsF()[(y * 64 + x) * 4];
        }
    }
    CYTEXYR_CHECK_NEAR(down.pixelsF()[0], sum / 16.0, 1e-5);
}

/// Smallest R value of a mip (NaN counts as -1).
float minRed(const Image& img, std::uint32_t layer, std::uint32_t mip) {
    float lowest = std::numeric_limits<float>::max();
    const float* p = img.pixelsF(layer, mip);
    for (std::size_t i = 0; i < img.data(layer, mip).size() / 16; ++i) {
        lowest = std::min(lowest, std::isnan(p[4 * i]) ? -1.0f : p[4 * i]);
    }
    return lowest;
}

Image makeSky(std::uint32_t w, std::uint32_t h, float sky, ColorSpace cs = ColorSpace::linear) {
    Image img = makeImage(w, h, cs, TextureUsage::hdrEnvironment);
    for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
        float* p = img.pixelsF() + 4 * i;
        p[0] = p[1] = p[2] = sky;
        p[3] = 1.0f;
    }
    return img;
}

void setTexel(Image& img, std::uint32_t x, std::uint32_t y, float v) {
    float* p = img.pixelsF() + (static_cast<std::size_t>(y) * img.width() + x) * 4;
    p[0] = p[1] = p[2] = v;
}

/// Green (stored value) of the visible parts: average of linear green weighted by alpha.
double visibleGreen(const Image& img, std::uint32_t mip) {
    double green = 0.0;
    double alpha = 0.0;
    for (std::size_t i = 0; i < img.data(0, mip).size() / 16; ++i) {
        const float* p = img.pixelsF(0, mip) + 4 * i;
        green += static_cast<double>(srgbToLinearReference(p[1])) * p[3];
        alpha += p[3];
    }
    return static_cast<double>(linearToSrgbReference(static_cast<float>(green / std::max(alpha, 1e-9))));
}

bool sameTexels(const Image& a, const Image& b, std::uint32_t mipA, std::uint32_t mipB) {
    bool same = a.layers() == b.layers() && a.mipExtent(mipA) == b.mipExtent(mipB);
    for (std::uint32_t layer = 0; same && layer < a.layers(); ++layer) {
        same = std::memcmp(a.data(layer, mipA).data(), b.data(layer, mipB).data(), a.data(layer, mipA).size()) == 0;
    }
    return same;
}

// What a transparent texel hides must not tint the visible ones: green leaves on transparent black
// darkened with distance (204 -> 164 at mip 2, 149 at mip 4).
void testAlphaWeightedColor() {
    const std::uint32_t n = 256;
    Image leaves = makeImage(n, n, ColorSpace::srgb, TextureUsage::albedo);
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
        const bool leaf = (((i % n) / 5 + (i / n) / 5) & 1) != 0;
        float* p = leaves.pixelsF() + 4 * i;
        p[0] = p[2] = leaf ? 0.2f : 0.0f;
        p[1] = leaf ? 0.8f : 0.0f;
        p[3] = leaf ? 1.0f : 0.0f;
    }
    for (std::uint32_t maxDimension : {0u, 100u}) { // mips, then the reduction of mip 0 as well
        TexCookSettings cook;
        cook.maxDimension = maxDimension;
        CookedTexture cooked;
        CYTEXYR_CHECK(cookTexture(leaves, cook, cooked).ok());
        Image decoded;
        CYTEXYR_CHECK(decodeImage(cooked.image, decoded).ok());
        for (std::uint32_t m : {0u, 2u, 4u}) {
            const double green = visibleGreen(decoded, m) * 255.0;
            std::printf("  leaves of green 204, max size %u, mip %u: visible green %.0f\n", maxDimension, m, green);
            CYTEXYR_CHECK_NEAR(green, 204.0, 3.0);
        }
    }

    // One color everywhere, any alpha: the same color in every texel of every mip, invisible ones
    // included (a bilinear lookup reads them next to the visible ones), ringing filters or not.
    std::mt19937 rng(23);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    Image flat = makeImage(n, 128, ColorSpace::linear, TextureUsage::ui);
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * 128; ++i) {
        float* p = flat.pixelsF() + 4 * i;
        p[0] = 0.25f;
        p[1] = 0.5f;
        p[2] = 0.75f;
        p[3] = (i % n) < 90 ? 0.0f : (uni(rng) < 0.5f ? 0.0f : uni(rng));
    }
    for (MipFilter f : kFilters) {
        for (ValueClamp clamp : {ValueClamp::zeroToOne, ValueClamp::none}) {
            Image chain = flat;
            MipSettings s;
            s.filter = f;
            s.clamp = clamp;
            CYTEXYR_CHECK(generateMipmaps(chain, s).ok());
            float worst = 0.0f;
            for (std::uint32_t m = 1; m < chain.mipLevels(); ++m) {
                for (std::size_t i = 0; i < chain.data(0, m).size() / 16; ++i) {
                    const float* p = chain.pixelsF(0, m) + 4 * i;
                    worst = std::max({worst, std::fabs(p[0] - 0.25f), std::fabs(p[1] - 0.5f), std::fabs(p[2] - 0.75f)});
                }
            }
            CYTEXYR_CHECK(worst < 2e-3f);
        }
    }

    // Visible color is conserved, and an area without any visible texel keeps its own.
    Image random = makeImage(n, n, ColorSpace::linear, TextureUsage::albedo);
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
        float* p = random.pixelsF() + 4 * i;
        const bool hidden = i % n < 128;
        p[0] = hidden ? 0.9f : 0.1f;
        p[1] = uni(rng);
        p[2] = 0.3f;
        p[3] = hidden ? 0.0f : uni(rng) * uni(rng);
    }
    const auto weightedMean = [](const Image& img, std::uint32_t m) {
        double sum = 0.0;
        double alpha = 0.0;
        for (std::size_t i = 0; i < img.data(0, m).size() / 16; ++i) {
            const float* p = img.pixelsF(0, m) + 4 * i;
            sum += static_cast<double>(p[1]) * p[3];
            alpha += p[3];
        }
        return sum / alpha;
    };
    MipSettings box;
    box.filter = MipFilter::box;
    Image chain = random;
    CYTEXYR_CHECK(generateMipmaps(chain, box).ok());
    for (std::uint32_t m = 1; m < chain.mipLevels() - 1; ++m) {
        CYTEXYR_CHECK_NEAR(weightedMean(chain, m), weightedMean(random, 0), 2e-3);
        CYTEXYR_CHECK_NEAR(chain.pixelsF(0, m)[0], 0.9, 2e-3); // first texel, in the hidden half
    }

    // Constant alpha, other usages and `off`: not a bit of difference. `on` forces it.
    const auto mips = [&](Image img, TextureUsage usage, AlphaWeighting weighting) {
        img.setUsage(usage);
        MipSettings s;
        s.alphaWeighting = weighting;
        CYTEXYR_CHECK(generateMipmaps(img, s).ok());
        img.setUsage(TextureUsage::albedo);
        return img;
    };
    Image opaque = random;
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
        opaque.pixelsF()[4 * i + 3] = 1.0f;
    }
    const auto equal = [](const Image& a, const Image& b) {
        bool same = a.mipLevels() == b.mipLevels();
        for (std::uint32_t m = 0; same && m < a.mipLevels(); ++m) {
            same = sameTexels(a, b, m, m);
        }
        return same;
    };
    CYTEXYR_CHECK(equal(mips(opaque, TextureUsage::albedo, AlphaWeighting::on), mips(opaque, TextureUsage::albedo, AlphaWeighting::off)));
    CYTEXYR_CHECK(equal(mips(random, TextureUsage::generic, AlphaWeighting::automatic), mips(random, TextureUsage::generic, AlphaWeighting::off)));
    CYTEXYR_CHECK(equal(mips(random, TextureUsage::generic, AlphaWeighting::on), mips(random, TextureUsage::ui, AlphaWeighting::automatic)));
    CYTEXYR_CHECK(!equal(mips(random, TextureUsage::albedo, AlphaWeighting::automatic), mips(random, TextureUsage::albedo, AlphaWeighting::off)));
}

/// Fine ridges, one or two texels wide, facing left and right.
Image makeRidges(std::uint32_t n, float slope, std::uint32_t texels = 2) {
    Image normals = makeImage(n, n, ColorSpace::data, TextureUsage::normalMap);
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
        const float x = ((i % n) & texels) != 0 ? slope : -slope;
        float* p = normals.pixelsF() + 4 * i;
        p[0] = x * 0.5f + 0.5f;
        p[1] = 0.5f;
        p[2] = std::sqrt(1.0f - x * x) * 0.5f + 0.5f;
        p[3] = 1.0f;
    }
    return normals;
}

// Halving an image with the settings of the mips gives mip 1, bit for bit, on any backend or job
// system: maxDimension and dropping mips are the same thing.
void testResizeLikeAMip() {
    ThreadPoolJobSystem pool(6);
    std::mt19937 rng(41);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    struct Case {
        TextureDimension dimension;
        std::uint32_t width, height, layers;
        ColorSpace colorSpace;
        TextureUsage usage;
    };
    const Case cases[] = {{TextureDimension::texture2D, 128, 64, 1, ColorSpace::srgb, TextureUsage::albedo},
                          {TextureDimension::texture2DArray, 64, 64, 3, ColorSpace::displayP3, TextureUsage::ui},
                          {TextureDimension::textureCube, 32, 32, 6, ColorSpace::linear, TextureUsage::hdrEnvironment},
                          {TextureDimension::texture2D, 64, 64, 1, ColorSpace::data, TextureUsage::normalMap},
                          {TextureDimension::texture2D, 64, 64, 1, ColorSpace::data, TextureUsage::ormMetallicRoughness}};
    for (const Case& c : cases) {
        ImageDesc d;
        d.dimension = c.dimension;
        d.format = PixelFormat::rgba32Float;
        d.width = c.width;
        d.height = c.height;
        d.layers = c.layers;
        d.colorSpace = c.colorSpace;
        d.usage = c.usage;
        Image img(d);
        for (std::uint32_t layer = 0; layer < c.layers; ++layer) {
            for (std::size_t i = 0; i < img.data(layer).size() / 4; ++i) {
                img.pixelsF(layer)[i] = uni(rng);
            }
        }
        const Image normals = makeRidges(c.width, 0.6f);
        MipSettings s;
        s.preserveAlphaCoverage = c.usage == TextureUsage::albedo;
        s.toksvigNormalMap = c.usage == TextureUsage::ormMetallicRoughness ? &normals : nullptr;
        s.backend = CpuBackend::scalar;
        Image chain = img;
        CYTEXYR_CHECK(generateMipmaps(chain, s).ok());
        s.backend = CpuBackend::automatic;
        s.jobs = &pool;
        Image half;
        CYTEXYR_CHECK(resizeImage(img, c.width / 2, c.height / 2, s, half).ok());
        CYTEXYR_CHECK(half.mipLevels() == 1 && half.colorSpace() == c.colorSpace && half.usage() == c.usage);
        CYTEXYR_CHECK(sameTexels(half, chain, 0, 1));
    }
    Image volume;
    ImageDesc d;
    d.dimension = TextureDimension::texture3D;
    d.format = PixelFormat::rgba32Float;
    d.width = d.height = d.depth = 4;
    CYTEXYR_CHECK(Image::create(d, volume).ok());
    CYTEXYR_CHECK(!resizeImage(volume, 2, 2, MipSettings{}, volume).ok());
}

// maxDimension reduces the normals too: a reduced normal map is made of unit normals, and the
// Toksvig map follows the image it goes with. That cook failed.
void testMaxDimensionReducesNormals() {
    TexCookSettings s;
    s.maxDimension = 128;
    s.format = PixelFormat::rgba32Float;
    CookedTexture cooked;
    CYTEXYR_CHECK(cookTexture(makeRidges(256, 0.7f), s, cooked).ok());
    for (std::uint32_t m = 0; m < 3; ++m) {
        double mean = 0.0;
        double shortest = 1.0;
        const std::size_t px = cooked.image.data(0, m).size() / 16;
        for (std::size_t i = 0; i < px; ++i) {
            const float* p = cooked.image.pixelsF(0, m) + 4 * i;
            const double x = p[0] * 2.0 - 1.0;
            const double y = p[1] * 2.0 - 1.0;
            const double z = p[2] * 2.0 - 1.0;
            const double length = std::sqrt(x * x + y * y + z * z);
            mean += length / static_cast<double>(px);
            shortest = std::min(shortest, length);
        }
        std::printf("  normals reduced to 128, mip %u: mean length %.3f, shortest %.3f\n", m, mean, shortest);
        CYTEXYR_CHECK(shortest > 0.999 && mean < 1.001);
    }

    // Roughness 0.3 over ridges. Reduced to the half, it is what mip 1 is without the reduction, and
    // the next mips do not count the lost normals twice, nor forget them. Ridges of one texel vanish
    // in the reduction, those of two in the next mip, and the random normals a bit at every step.
    Image random = makeImage(256, 256, ColorSpace::data, TextureUsage::normalMap);
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> slope(-0.2f, 0.2f);
    for (std::size_t i = 0; i < 256u * 256u; ++i) {
        const float x = slope(rng);
        const float y = slope(rng);
        random.pixelsF()[4 * i] = x * 0.5f + 0.5f;
        random.pixelsF()[4 * i + 1] = y * 0.5f + 0.5f;
        random.pixelsF()[4 * i + 2] = std::sqrt(1.0f - x * x - y * y) * 0.5f + 0.5f;
    }
    Image orm = makeImage(256, 256, ColorSpace::data, TextureUsage::ormMetallicRoughness);
    for (std::size_t i = 0; i < 256u * 256u; ++i) {
        orm.pixelsF()[4 * i] = 1.0f;
        orm.pixelsF()[4 * i + 1] = 0.3f;
        orm.pixelsF()[4 * i + 3] = 1.0f;
    }
    const auto roughness = [](const CookedTexture& c, std::uint32_t mip) {
        double sum = 0.0;
        const std::size_t px = c.image.data(0, mip).size() / 16;
        for (std::size_t i = 0; i < px; ++i) {
            sum += static_cast<double>(c.image.pixelsF(0, mip)[4 * i + 1]);
        }
        return sum / static_cast<double>(px);
    };
    for (const Image& normals : {makeRidges(256, 0.5f, 1), makeRidges(256, 0.5f, 2), random}) {
        s.mips.toksvigNormalMap = &normals;
        s.maxDimension = 128;
        CookedTexture reduced;
        const Status status = cookTexture(orm, s, reduced);
        CYTEXYR_CHECK(status.ok());
        s.maxDimension = 0;
        CookedTexture whole;
        CYTEXYR_CHECK(cookTexture(orm, s, whole).ok());
        for (std::uint32_t m = 0; status.ok() && m < 6; ++m) {
            std::printf("  Toksvig, reduced mip %u: roughness %.4f, mip %u of the whole image %.4f\n", m,
                        roughness(reduced, m), m + 1, roughness(whole, m + 1));
            CYTEXYR_CHECK_NEAR(roughness(reduced, m), roughness(whole, m + 1), 0.01);
        }
        CYTEXYR_CHECK(roughness(whole, 2) > 0.33); // the normals do widen it
    }

    // The size of the reduced image is accepted as well: it was the only one that worked.
    const Image small = makeRidges(128, 0.5f);
    s.maxDimension = 128;
    s.mips.toksvigNormalMap = &small;
    CYTEXYR_CHECK(cookTexture(orm, s, cooked).ok());
    CYTEXYR_CHECK_NEAR(roughness(cooked, 0), 0.3, 1e-4);
    const Image other = makeRidges(64, 0.5f);
    s.mips.toksvigNormalMap = &other;
    CYTEXYR_CHECK(!cookTexture(orm, s, cooked).ok());
}

// maxDimension is the size of the longest side, exactly: 564 gave 511 instead of 512.
void testMaxDimensionIsExact() {
    TexCookSettings s;
    s.generateMips = false;
    s.format = PixelFormat::rgba8Unorm;
    int wrong = 0;
    int tried = 0;
    const auto cookedSize = [&](std::uint32_t w, std::uint32_t h, std::uint32_t longest) {
        s.maxDimension = longest;
        CookedTexture cooked;
        CYTEXYR_CHECK(cookTexture(makeImage(w, h, ColorSpace::data, TextureUsage::generic), s, cooked).ok());
        return cooked.image.mipExtent(0);
    };
    for (std::uint32_t longest : {64u, 100u, 512u, 1024u}) {
        for (std::uint32_t size = longest + 1; size <= longest * 4; size += 1 + longest / 64) {
            const bool tall = (size & 1) != 0;
            const Extent3D e = tall ? cookedSize(1, size, longest) : cookedSize(size, 1, longest);
            ++tried;
            wrong += (tall ? e.height : e.width) != longest || (tall ? e.width : e.height) != 1 ? 1 : 0;
        }
    }
    std::printf("  max size: %d of %d sizes reduced to something else\n", wrong, tried);
    CYTEXYR_CHECK(wrong == 0);
    CYTEXYR_CHECK(cookedSize(564, 282, 512) == (Extent3D{512, 256, 1}));
    CYTEXYR_CHECK(cookedSize(1000, 333, 500) == (Extent3D{500, 167, 1})); // nearest, 166.5 rounded up
    CYTEXYR_CHECK(cookedSize(300, 200, 300) == (Extent3D{300, 200, 1}));  // already fits
}

// Reducing mip 0 with a sharp filter must not ring below the darkest texel: next to a sun the
// undershoot was negative, which BC6H stores as black.
void testResizeStaysInRange() {
    Image sky = makeSky(1024, 512, 0.5f);
    for (std::uint32_t y = 100; y < 112; ++y) {
        for (std::uint32_t x = 300; x < 312; ++x) {
            setTexel(sky, x, y, 5000.0f);
        }
    }
    for (MipFilter f : kFilters) {
        for (std::uint32_t size : {512u, 700u, 2048u}) {
            Image out;
            CYTEXYR_CHECK(resizeImage(sky, size, size / 2, f, MipWrap::clamp, out).ok());
            float highest = 0.0f;
            for (std::size_t i = 0; i < out.data().size() / 16; ++i) {
                highest = std::max(highest, out.pixelsF()[4 * i]);
            }
            CYTEXYR_CHECK(minRed(out, 0, 0) >= 0.5f && highest <= 5000.0f);
        }
    }
    TexCookSettings cook;
    cook.quality = EncodeQuality::fast;
    cook.maxDimension = 512;
    CookedTexture cooked;
    CYTEXYR_CHECK(cookTexture(sky, cook, cooked).ok());
    CYTEXYR_CHECK(cooked.image.width() == 512 && cooked.image.height() == 256);
    Image decoded;
    CYTEXYR_CHECK(decodeImage(cooked.image, decoded).ok());
    CYTEXYR_CHECK(minRed(decoded, 0, 0) > 0.25f);
}

// One infinite texel (a half-float sun that saturated) must not turn into NaN: inf - inf in the
// negative lobes of a filter, inf * 0 in a bilinear lookup, inf - inf in a color matrix.
void testNonFiniteSources() {
    const float inf = std::numeric_limits<float>::infinity();
    for (float sun : {inf, std::numeric_limits<float>::max()}) {
        Image sky = makeSky(256, 256, 1.0f);
        setTexel(sky, 100, 100, sun);
        for (MipFilter f : kFilters) {
            Image chain = sky;
            MipSettings s;
            s.filter = f;
            CYTEXYR_CHECK(generateMipmaps(chain, s).ok());
            CYTEXYR_CHECK(chain.pixelsF()[(100 * 256 + 100) * 4] == sun); // mip 0 is kept as is
            float lowest = 1.0f;
            for (std::uint32_t m = 1; m < chain.mipLevels(); ++m) {
                lowest = std::min(lowest, minRed(chain, 0, m));
            }
            CYTEXYR_CHECK(lowest >= 1.0f);
        }
        Image small;
        CYTEXYR_CHECK(resizeImage(sky, 128, 128, MipFilter::kaiser, MipWrap::clamp, small).ok());
        CYTEXYR_CHECK(allFinite(small));
        Image cube;
        CYTEXYR_CHECK(equirectToCubemap(sky, 32, cube).ok());
        CYTEXYR_CHECK(allFinite(cube));
        cube.pixelsF(2)[0] = sun;
        Image equirect;
        CYTEXYR_CHECK(cubemapToEquirect(cube, 64, 32, equirect).ok());
        CYTEXYR_CHECK(allFinite(equirect));

        // The whole cook, with and without a color matrix that has negative terms (AP1 -> Rec.709).
        for (ColorSpace cs : {ColorSpace::linear, ColorSpace::acesCg}) {
            Image source = sky;
            source.setColorSpace(cs);
            TexCookSettings cook;
            cook.quality = EncodeQuality::fast;
            cook.overrideColorSpace = true;
            cook.colorSpace = ColorSpace::linear;
            CookedTexture cooked;
            CYTEXYR_CHECK(cookTexture(source, cook, cooked).ok());
            Image decoded;
            CYTEXYR_CHECK(decodeImage(cooked.image, decoded).ok());
            CYTEXYR_CHECK(decoded.pixelsF()[(100 * 256 + 100) * 4] > 60000.0f); // still the sun
            float lowest = 1.0f;
            for (std::uint32_t m = 0; m < decoded.mipLevels(); ++m) {
                lowest = std::min(lowest, minRed(decoded, 0, m));
            }
            CYTEXYR_CHECK(lowest > 0.9f);
        }
    }
    // NaN texels count as 0, negative infinity as the lowest half float.
    Image bad = makeSky(64, 64, 1.0f);
    setTexel(bad, 10, 10, std::numeric_limits<float>::quiet_NaN());
    setTexel(bad, 40, 40, -inf);
    MipSettings s;
    s.clamp = ValueClamp::none;
    CYTEXYR_CHECK(generateMipmaps(bad, s).ok());
    bool finite = true;
    for (std::uint32_t m = 1; m < bad.mipLevels(); ++m) {
        finite = finite && minRed(bad, 0, m) >= -65504.0f * 2.0f && std::isfinite(minRed(bad, 0, m));
        for (std::size_t i = 0; i < bad.data(0, m).size() / 4; ++i) {
            finite = finite && std::isfinite(bad.pixelsF(0, m)[i]);
        }
    }
    CYTEXYR_CHECK(finite);
}

} // namespace

int main() {
    testKernels();
    testMeanConservation();
    testLinearLight();
    testNpotAndRanges();
    testNormalMaps();
    testToksvig();
    testAlphaCoverage();
    testAlphaCoverageKeepsShape();
    testCubemapMips();
    testVolumesAndArrays();
    testDeterminismAndParity();
    testResize();
    testResizeStaysInRange();
    testMaxDimensionIsExact();
    testMaxDimensionReducesNormals();
    testAlphaWeightedColor();
    testResizeLikeAMip();
    testNonFiniteSources();
    return cytexyr::test::finish("cytexyr_mipmap_toksvig_regression");
}
