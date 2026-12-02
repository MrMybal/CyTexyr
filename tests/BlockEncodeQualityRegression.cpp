// Jalon 3: block encoders (BC1/BC3/BC4/BC5/BC6H/BC7 + ASTC opt-in) quality (PSNR/RMSE through the
// independent bcdec decoder), bit-exact determinism 1 thread == N threads, texture cooker format
// selection, `.cytex` / KTX2 round trips, ITileCompressor plumbing and corruption handling.

#include "cytexyr/CyTexyr.h"
#include "TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <random>
#include <vector>

using namespace cytexyr;
namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    const fs::path p = fs::temp_directory_path() / "cytexyr_tests" / "cook";
    fs::create_directories(p);
    return p;
}

Image makeF(std::uint32_t w, std::uint32_t h, ColorSpace cs, TextureUsage usage) {
    ImageDesc d;
    d.width = w;
    d.height = h;
    d.format = PixelFormat::rgba32Float;
    d.colorSpace = cs;
    d.usage = usage;
    return Image(d);
}

/// Photographic-like albedo: smooth gradients, mid-frequency detail and a few hard edges.
Image makeAlbedo(std::uint32_t w, std::uint32_t h, bool alpha) {
    Image img = makeF(w, h, ColorSpace::srgb, TextureUsage::albedo);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(w);
            const float v = static_cast<float>(y) / static_cast<float>(h);
            float* p = img.pixelsF() + (static_cast<std::size_t>(y) * w + x) * 4;
            p[0] = 0.15f + 0.7f * u + 0.08f * std::sin(v * 31.0f);
            p[1] = 0.25f + 0.5f * v + 0.06f * std::sin((u + v) * 23.0f);
            p[2] = 0.4f + 0.3f * std::sin(u * 9.0f) * std::cos(v * 7.0f);
            if (((x / 37) + (y / 29)) % 5 == 0) { // hard-edged patches
                p[0] = 0.9f;
                p[1] = 0.1f;
            }
            p[3] = alpha ? std::clamp(0.5f + 0.5f * std::sin(u * 11.0f + v * 5.0f), 0.0f, 1.0f) : 1.0f;
            for (int c = 0; c < 4; ++c) {
                p[c] = std::clamp(p[c], 0.0f, 1.0f);
            }
        }
    }
    return img;
}

Image makeNormalMap(std::uint32_t n) {
    Image img = makeF(n, n, ColorSpace::data, TextureUsage::normalMap);
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(n);
            const float v = static_cast<float>(y) / static_cast<float>(n);
            const float nx = 0.45f * std::sin(u * 25.0f) * std::cos(v * 4.0f);
            const float ny = 0.45f * std::cos(v * 19.0f + u * 3.0f);
            const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
            float* p = img.pixelsF() + (static_cast<std::size_t>(y) * n + x) * 4;
            p[0] = nx * 0.5f + 0.5f;
            p[1] = ny * 0.5f + 0.5f;
            p[2] = nz * 0.5f + 0.5f;
            p[3] = 1.0f;
        }
    }
    return img;
}

/// HDR sky: smooth gradient spanning ~4 decades plus a bright sun.
Image makeHdr(std::uint32_t w, std::uint32_t h, bool signedValues) {
    Image img = makeF(w, h, ColorSpace::linear, TextureUsage::hdrEnvironment);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(w);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(h);
            const float base = std::exp2(-6.0f + 12.0f * (1.0f - v)); // 1/64 .. 64
            const float du = u - 0.7f;
            const float dv = v - 0.25f;
            const float sun = 3000.0f * std::exp(-(du * du + dv * dv) * 900.0f);
            float* p = img.pixelsF() + (static_cast<std::size_t>(y) * w + x) * 4;
            p[0] = base * (0.6f + 0.4f * u) + sun;
            p[1] = base * 0.8f + sun * 0.9f;
            p[2] = base * (1.0f - 0.3f * u) + sun * 0.7f;
            p[3] = 1.0f;
            if (signedValues && ((x / 8 + y / 8) & 1u) != 0u) {
                p[0] = -p[0];
                p[2] = -p[2] * 0.5f;
            }
        }
    }
    return img;
}

struct QualityResult {
    double psnr;
    double rmse;
};

QualityResult encodeAndMeasure(const Image& src, PixelFormat f, std::uint32_t mask, EncodeQuality q = EncodeQuality::normal) {
    std::vector<std::uint8_t> blocks;
    BlockEncodeSettings s;
    s.quality = q;
    const Status st = encodeSurface(src.pixelsF(), src.width(), src.height(), f, s, blocks);
    CYTEXYR_CHECK(st.ok());
    CYTEXYR_CHECK(blocks.size() == surfaceByteSize(f, src.width(), src.height()));
    std::vector<float> dec;
    CYTEXYR_CHECK(decodeSurface(blocks.data(), blocks.size(), src.width(), src.height(), f, dec).ok());
    Image d = makeF(src.width(), src.height(), src.colorSpace(), src.usage());
    std::memcpy(d.pixelsF(), dec.data(), dec.size() * 4);
    const ErrorMetrics m = computeErrorMetrics(src, d, mask, 1.0);
    return {m.psnr, m.rmse};
}

void testLdrQuality() {
    const Image albedo = makeAlbedo(256, 256, false);
    const Image albedoA = makeAlbedo(256, 256, true);
    struct Case {
        const char* name;
        const Image* img;
        PixelFormat f;
        std::uint32_t mask;
        double minPsnr;
    };
    const Case cases[] = {
        {"BC1 rgb", &albedo, PixelFormat::bc1RgbaSrgb, 0x7, 33.0},
        {"BC3 rgb", &albedoA, PixelFormat::bc3Srgb, 0x7, 33.0},
        {"BC3 alpha", &albedoA, PixelFormat::bc3Srgb, 0x8, 40.0},
        {"BC4 r", &albedo, PixelFormat::bc4Unorm, 0x1, 40.0},
        {"BC7 rgb", &albedo, PixelFormat::bc7Srgb, 0x7, 40.0},
        {"BC7 rgba", &albedoA, PixelFormat::bc7Unorm, 0xF, 38.0},
    };
    for (const Case& c : cases) {
        const QualityResult r = encodeAndMeasure(*c.img, c.f, c.mask);
        std::printf("  %-10s %-16s PSNR %6.2f dB  RMSE %.5f\n", c.name, pixelFormatName(c.f), r.psnr, r.rmse);
        CYTEXYR_CHECK(r.psnr >= c.minPsnr);
    }
    // Higher quality is never worse than fast on BC7.
    const QualityResult fast = encodeAndMeasure(albedo, PixelFormat::bc7Unorm, 0x7, EncodeQuality::fast);
    const QualityResult high = encodeAndMeasure(albedo, PixelFormat::bc7Unorm, 0x7, EncodeQuality::high);
    std::printf("  BC7 fast %.2f dB / high %.2f dB\n", fast.psnr, high.psnr);
    CYTEXYR_CHECK(high.psnr + 0.05 >= fast.psnr);
}

void testNormalBc5() {
    const Image nm = makeNormalMap(256);
    const QualityResult r = encodeAndMeasure(nm, PixelFormat::bc5Unorm, 0x3);
    std::vector<std::uint8_t> blocks;
    CYTEXYR_CHECK(encodeSurface(nm.pixelsF(), 256, 256, PixelFormat::bc5Unorm, {}, blocks).ok());
    std::vector<float> dec;
    CYTEXYR_CHECK(decodeSurface(blocks.data(), blocks.size(), 256, 256, PixelFormat::bc5Unorm, dec).ok());
    // Reconstruct Z exactly as a shader would and measure the angular error.
    double sumDeg = 0.0;
    double maxDeg = 0.0;
    for (std::size_t i = 0; i < 256 * 256; ++i) {
        const float* s = nm.pixelsF() + 4 * i;
        const double ax = s[0] * 2.0 - 1.0;
        const double ay = s[1] * 2.0 - 1.0;
        const double az = s[2] * 2.0 - 1.0;
        const double bx = dec[4 * i] * 2.0 - 1.0;
        const double by = dec[4 * i + 1] * 2.0 - 1.0;
        const double bz = std::sqrt(std::max(0.0, 1.0 - bx * bx - by * by));
        const double la = std::sqrt(ax * ax + ay * ay + az * az);
        const double lb = std::sqrt(bx * bx + by * by + bz * bz);
        const double cosang = std::clamp((ax * bx + ay * by + az * bz) / (la * lb), -1.0, 1.0);
        const double deg = std::acos(cosang) * 57.29577951308232;
        sumDeg += deg;
        maxDeg = std::max(maxDeg, deg);
    }
    const double meanDeg = sumDeg / (256.0 * 256.0);
    std::printf("  BC5 normals    PSNR %6.2f dB  mean angular error %.3f deg (max %.2f)\n", r.psnr, meanDeg, maxDeg);
    CYTEXYR_CHECK(r.psnr >= 40.0);
    CYTEXYR_CHECK(meanDeg < 0.5);
    CYTEXYR_CHECK(maxDeg < 3.0);
}

double logRmse(const float* a, const float* b, std::size_t texels) {
    double se = 0.0;
    for (std::size_t i = 0; i < texels; ++i) {
        for (int c = 0; c < 3; ++c) {
            const double x = std::log2(std::max(1e-4, static_cast<double>(std::fabs(a[4 * i + c]))));
            const double y = std::log2(std::max(1e-4, static_cast<double>(std::fabs(b[4 * i + c]))));
            se += (x - y) * (x - y);
        }
    }
    return std::sqrt(se / (static_cast<double>(texels) * 3.0));
}

void testBc6h() {
    for (bool sgn : {false, true}) {
        const Image hdr = makeHdr(256, 128, sgn);
        const PixelFormat f = sgn ? PixelFormat::bc6hSfloat : PixelFormat::bc6hUfloat;
        std::vector<std::uint8_t> blocks;
        CYTEXYR_CHECK(encodeSurface(hdr.pixelsF(), 256, 128, f, {}, blocks).ok());
        std::vector<float> dec;
        CYTEXYR_CHECK(decodeSurface(blocks.data(), blocks.size(), 256, 128, f, dec).ok());
        const double lr = logRmse(hdr.pixelsF(), dec.data(), 256 * 128);
        // Tonemapped PSNR (x / (1 + x)) as perceived on screen.
        Image a = makeF(256, 128, ColorSpace::linear, TextureUsage::hdrEnvironment);
        Image b = a;
        for (std::size_t i = 0; i < 256 * 128 * 4; ++i) {
            const float x = std::fabs(hdr.pixelsF()[i]);
            const float y = std::fabs(dec[i]);
            a.pixelsF()[i] = x / (1.0f + x);
            b.pixelsF()[i] = y / (1.0f + y);
        }
        const ErrorMetrics m = computeErrorMetrics(a, b, 0x7);
        bool signsOk = true;
        for (std::size_t i = 0; i < 256 * 128; ++i) {
            for (int c = 0; c < 3; ++c) {
                const float s = hdr.pixelsF()[4 * i + c];
                const float d = dec[4 * i + c];
                if (std::fabs(s) > 0.05f && (s < 0.0f) != (d < 0.0f)) {
                    signsOk = false;
                }
            }
        }
        std::printf("  BC6H %-6s    log2 RMSE %.4f  tonemapped PSNR %.2f dB\n", sgn ? "sfloat" : "ufloat", lr, m.psnr);
        CYTEXYR_CHECK(lr < 0.06);
        CYTEXYR_CHECK(m.psnr > 40.0);
        CYTEXYR_CHECK(signsOk);
    }
    // Constant blocks are reproduced at (almost) half precision, across 9 decades.
    for (float value : {0.0f, 1e-4f, 0.5f, 1.0f, 3.75f, 100.0f, 4000.0f, 60000.0f}) {
        float rgb[48];
        for (int i = 0; i < 16; ++i) {
            rgb[i * 3 + 0] = value;
            rgb[i * 3 + 1] = value * 0.5f;
            rgb[i * 3 + 2] = value * 0.25f;
        }
        std::uint8_t block[16];
        encodeBc6hBlock(rgb, false, EncodeQuality::normal, block);
        std::vector<float> dec;
        CYTEXYR_CHECK(decodeSurface(block, 16, 4, 4, PixelFormat::bc6hUfloat, dec).ok());
        const double rel = value == 0.0f ? std::fabs(dec[0]) : std::fabs(dec[0] - value) / value;
        CYTEXYR_CHECK(rel < 2e-3);
    }
    // Negative / NaN inputs on the unsigned format never produce garbage.
    float bad[48];
    for (int i = 0; i < 48; ++i) {
        bad[i] = (i % 3 == 0) ? -5.0f : (i % 3 == 1 ? std::nanf("") : 1e9f);
    }
    std::uint8_t block[16];
    encodeBc6hBlock(bad, false, EncodeQuality::high, block);
    std::vector<float> dec;
    CYTEXYR_CHECK(decodeSurface(block, 16, 4, 4, PixelFormat::bc6hUfloat, dec).ok());
    CYTEXYR_CHECK(std::isfinite(dec[0]) && dec[0] >= 0.0f && dec[2] > 60000.0f);
}

void testDeterminism() {
    const Image albedo = makeAlbedo(203, 157, true); // odd size: partial edge blocks
    const Image hdr = makeHdr(96, 64, false);
    ThreadPoolJobSystem pool(8);
    for (PixelFormat f : {PixelFormat::bc1RgbaUnorm, PixelFormat::bc3Unorm, PixelFormat::bc4Unorm, PixelFormat::bc5Unorm,
                          PixelFormat::bc7Srgb, PixelFormat::bc6hUfloat, PixelFormat::bc6hSfloat,
                          PixelFormat::astc4x4Srgb, PixelFormat::astc6x6Unorm}) {
        if (!canEncodeFormat(f)) {
            continue;
        }
        const Image& src = pixelFormatInfo(f).family == BlockFamily::bc6h ? hdr : albedo;
        BlockEncodeSettings serial;
        BlockEncodeSettings parallel;
        parallel.jobs = &pool;
        std::vector<std::uint8_t> a;
        std::vector<std::uint8_t> b;
        std::vector<std::uint8_t> c;
        CYTEXYR_CHECK(encodeSurface(src.pixelsF(), src.width(), src.height(), f, serial, a).ok());
        CYTEXYR_CHECK(encodeSurface(src.pixelsF(), src.width(), src.height(), f, parallel, b).ok());
        CYTEXYR_CHECK(encodeSurface(src.pixelsF(), src.width(), src.height(), f, parallel, c).ok());
        CYTEXYR_CHECK(a == b && b == c);
        std::printf("  %-16s 1 thread == 8 threads: %s\n", pixelFormatName(f), a == b ? "bit-exact" : "DIFFERENT");
    }
    // Whole cook -> .cytex is byte identical with any job system.
    TexCookSettings s1;
    TexCookSettings s8;
    s8.jobs = &pool;
    std::vector<std::uint8_t> f1;
    std::vector<std::uint8_t> f8;
    CYTEXYR_CHECK(cookToCytex(albedo, s1, f1).ok());
    CYTEXYR_CHECK(cookToCytex(albedo, s8, f8).ok());
    CYTEXYR_CHECK(!f1.empty() && f1 == f8);
    std::printf("  cook -> .cytex (%zu bytes): 1 thread == 8 threads: %s\n", f1.size(), f1 == f8 ? "bit-exact" : "DIFFERENT");
}

void testFormatSelectionAndCooker() {
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::albedo, TargetPlatform::pc) == PixelFormat::bc7Srgb);
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::normalMap, TargetPlatform::pc) == PixelFormat::bc5Unorm);
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::hdrEnvironment, TargetPlatform::pc) == PixelFormat::bc6hUfloat);
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::mask, TargetPlatform::pc) == PixelFormat::bc4Unorm);
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::ormMetallicRoughness, TargetPlatform::pc) == PixelFormat::bc7Unorm);
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::albedo, TargetPlatform::android, true) == PixelFormat::astc4x4Srgb);
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::albedo, TargetPlatform::android, false) == PixelFormat::rgba8Srgb);
    CYTEXYR_CHECK(selectTextureFormat(TextureUsage::hdrEnvironment, TargetPlatform::apple, true) == PixelFormat::astc4x4Float);

    CookedTexture c;
    // Albedo (sRGB source) -> BC7 sRGB, full chain, color space preserved.
    CYTEXYR_CHECK(cookTexture(makeAlbedo(128, 64, false), {}, c).ok());
    CYTEXYR_CHECK(c.image.format() == PixelFormat::bc7Srgb && c.image.colorSpace() == ColorSpace::srgb);
    CYTEXYR_CHECK(c.image.mipLevels() == 8 && c.image.usage() == TextureUsage::albedo);
    // A linear-light albedo source is encoded to sRGB for 8-bit storage.
    Image lin = makeAlbedo(64, 64, false);
    CYTEXYR_CHECK(convertColorSpace(lin, ColorSpace::linear).ok());
    CYTEXYR_CHECK(cookTexture(lin, {}, c).ok());
    CYTEXYR_CHECK(c.image.format() == PixelFormat::bc7Srgb && c.image.colorSpace() == ColorSpace::srgb);
    Image back;
    CYTEXYR_CHECK(decodeImage(c.image, back).ok());
    const ErrorMetrics m = computeErrorMetrics(makeAlbedo(64, 64, false), back, 0x7);
    CYTEXYR_CHECK(m.psnr > 38.0);
    // Normal map: data, BC5, renormalized mips.
    CYTEXYR_CHECK(cookTexture(makeNormalMap(64), {}, c).ok());
    CYTEXYR_CHECK(c.image.format() == PixelFormat::bc5Unorm && c.image.colorSpace() == ColorSpace::data);
    // HDR: BC6H, linear.
    CYTEXYR_CHECK(cookTexture(makeHdr(64, 32, false), {}, c).ok());
    CYTEXYR_CHECK(c.image.format() == PixelFormat::bc6hUfloat && c.image.colorSpace() == ColorSpace::linear);
    // ORM: BC7 UNORM data.
    Image orm = makeAlbedo(32, 32, false);
    orm.setUsage(TextureUsage::ormMetallicRoughness);
    CYTEXYR_CHECK(cookTexture(orm, {}, c).ok());
    CYTEXYR_CHECK(c.image.format() == PixelFormat::bc7Unorm && c.image.colorSpace() == ColorSpace::data);
    // HDRI equirect -> BC6H cubemap.
    Image cube;
    CYTEXYR_CHECK(equirectToCubemap(makeHdr(128, 64, false), 32, cube).ok());
    CYTEXYR_CHECK(cookTexture(cube, {}, c).ok());
    CYTEXYR_CHECK(c.image.dimension() == TextureDimension::textureCube && c.image.layers() == 6 &&
                  c.image.format() == PixelFormat::bc6hUfloat && c.image.mipLevels() == 6);
    // 3D LUT stays uncompressed with a 3D mip chain.
    ImageDesc ld;
    ld.dimension = TextureDimension::texture3D;
    ld.format = PixelFormat::rgba32Float;
    ld.width = ld.height = ld.depth = 16;
    ld.colorSpace = ColorSpace::linear;
    ld.usage = TextureUsage::lut3D;
    CYTEXYR_CHECK(cookTexture(Image(ld), {}, c).ok());
    CYTEXYR_CHECK(c.image.format() == PixelFormat::rgba16Float && c.image.mipLevels() == 5 && c.image.depth() == 16);
    // Max size.
    TexCookSettings small;
    small.maxDimension = 32;
    CYTEXYR_CHECK(cookTexture(makeAlbedo(128, 64, false), small, c).ok());
    CYTEXYR_CHECK(c.image.width() == 32 && c.image.height() == 16);
    // Explicit unsupported encodes fail cleanly.
    TexCookSettings snorm;
    snorm.format = PixelFormat::bc5Snorm;
    CYTEXYR_CHECK(cookTexture(makeNormalMap(16), snorm, c).code() == StatusCode::unsupported);
}

void testCytexRoundTrip() {
    CookedTexture cooked;
    TexCookSettings s;
    CYTEXYR_CHECK(cookTexture(makeAlbedo(300, 200, true), s, cooked).ok());
    std::vector<std::uint8_t> file;
    CYTEXYR_CHECK(writeCookedCytex(cooked, s, file).ok());
    CYTEXYR_CHECK(std::memcmp(file.data(), "CYTEXYR\x01", 8) == 0);
    CYTEXYR_CHECK(detectImageFileFormat(file) == ImageFileFormat::cytex);
    MemoryReadSource mem(file.data(), file.size());
    CountingReadSource counting(mem);
    CytexReader reader;
    CYTEXYR_CHECK(reader.open(counting).ok());
    CYTEXYR_CHECK(counting.readCalls() == 2); // header, then directory
    const TextureAsset& a = reader.asset();
    CYTEXYR_CHECK(a.width == 300 && a.height == 200 && a.mipCount == 9 && a.format == PixelFormat::bc7Srgb);
    CYTEXYR_CHECK(a.colorSpace == ColorSpace::srgb && a.usage == TextureUsage::albedo);
    CYTEXYR_CHECK(a.mipTailFirstLevel == 3); // 37x25 is the first mip <= 64
    CYTEXYR_CHECK(a.fileSize == file.size() && !a.isSvt());
    CYTEXYR_CHECK(reader.verifyContentHash().ok());
    for (std::uint32_t m = 0; m < a.mipCount; ++m) {
        const CytexMipEntry& e = a.mipEntry(0, m);
        if (m < a.mipTailFirstLevel) {
            CYTEXYR_CHECK(e.offset % kCytexPageAlignment == 0); // 4 KiB aligned high mips
        } else {
            CYTEXYR_CHECK(e.offset >= a.mipTailOffset && e.offset + e.storedSize <= a.mipTailOffset + a.mipTailSize);
        }
        counting.resetCounters();
        std::vector<std::uint8_t> mip;
        CYTEXYR_CHECK(reader.readMip(0, m, mip).ok());
        CYTEXYR_CHECK(counting.readCalls() == 1 && counting.bytesRead() == e.storedSize);
        CYTEXYR_CHECK(mip.size() == cooked.image.data(0, m).size() &&
                      std::memcmp(mip.data(), cooked.image.data(0, m).data(), mip.size()) == 0);
    }
    // Mip tail in one request, sub-views match.
    counting.resetCounters();
    std::vector<std::uint8_t> tail;
    CYTEXYR_CHECK(reader.readMipTail(tail).ok());
    CYTEXYR_CHECK(counting.readCalls() == 1 && tail.size() == a.mipTailSize);
    for (std::uint32_t m = a.mipTailFirstLevel; m < a.mipCount; ++m) {
        const auto view = reader.tailSubresource(tail, 0, m);
        CYTEXYR_CHECK(view.size() == cooked.image.data(0, m).size() &&
                      std::memcmp(view.data(), cooked.image.data(0, m).data(), view.size()) == 0);
    }
    // Generic image loader understands .cytex, and KTX2 round-trips the cooked texture.
    Image loaded;
    CYTEXYR_CHECK(loadImageFromMemory(file, loaded).ok());
    CYTEXYR_CHECK(loaded.desc() == cooked.image.desc());
    std::vector<std::uint8_t> ktx;
    CYTEXYR_CHECK(saveImageToMemory(cooked.image, ImageFileFormat::ktx2, ktx).ok());
    Image fromKtx;
    CYTEXYR_CHECK(loadImageFromMemory(ktx, fromKtx).ok());
    CYTEXYR_CHECK(fromKtx.desc() == cooked.image.desc());
    CYTEXYR_CHECK(std::memcmp(fromKtx.data(0, 0).data(), cooked.image.data(0, 0).data(), fromKtx.data(0, 0).size()) == 0);
    std::vector<std::uint8_t> ktx2;
    CYTEXYR_CHECK(cookToKtx2(makeAlbedo(300, 200, true), s, ktx2).ok());
    CYTEXYR_CHECK(ktx == ktx2);

    // Corruption: hash mismatch on a payload byte flip; structural damage fails to open.
    std::vector<std::uint8_t> damaged = file;
    damaged[damaged.size() - 100] ^= 0x40;
    MemoryReadSource dmem(damaged.data(), damaged.size());
    CytexReader dreader;
    CYTEXYR_CHECK(dreader.open(dmem).ok());
    CYTEXYR_CHECK(dreader.verifyContentHash().code() == StatusCode::corruptData);
    std::mt19937 rng(3);
    int badOpens = 0;
    for (int i = 0; i < 300; ++i) {
        std::vector<std::uint8_t> m = file;
        m[rng() % static_cast<std::uint32_t>(a.headerAndDirectorySize())] ^= static_cast<std::uint8_t>(1u << (rng() % 8));
        MemoryReadSource ms(m.data(), m.size());
        CytexReader r;
        if (r.open(ms).ok()) {
            // Whatever parses must stay within bounds.
            for (std::uint32_t mip = 0; mip < r.asset().mipCount; ++mip) {
                std::vector<std::uint8_t> tmp;
                (void)r.readMip(0, mip, tmp);
            }
        } else {
            ++badOpens;
        }
    }
    CYTEXYR_CHECK(badOpens > 200);
    for (std::size_t cut : {std::size_t(10), std::size_t(70), static_cast<std::size_t>(a.headerAndDirectorySize() - 1),
                            file.size() - 1}) {
        MemoryReadSource ms(file.data(), cut);
        CytexReader r;
        CYTEXYR_CHECK(!r.open(ms).ok());
    }
    // Same inputs -> same bytes; file written to disk reads back.
    std::vector<std::uint8_t> again;
    CYTEXYR_CHECK(writeCookedCytex(cooked, s, again).ok());
    CYTEXYR_CHECK(again == file);
    CYTEXYR_CHECK(writeCytexFile(tempDir() / "albedo.cytex", cooked.image, CytexWriteOptions{}).ok());
    std::unique_ptr<FileReadSource> fsrc;
    CYTEXYR_CHECK(FileReadSource::open(tempDir() / "albedo.cytex", fsrc).ok());
    CytexReader freader;
    CYTEXYR_CHECK(freader.open(*fsrc).ok() && freader.verifyContentHash().ok());

    // Cubemap + array layout.
    Image cube;
    CYTEXYR_CHECK(equirectToCubemap(makeHdr(128, 64, false), 128, cube).ok());
    CYTEXYR_CHECK(cookTexture(cube, s, cooked).ok());
    CYTEXYR_CHECK(writeCookedCytex(cooked, s, file).ok());
    MemoryReadSource cmem(file.data(), file.size());
    CytexReader creader;
    CYTEXYR_CHECK(creader.open(cmem).ok());
    CYTEXYR_CHECK(creader.asset().layers == 6 && creader.asset().dimension == TextureDimension::textureCube);
    CYTEXYR_CHECK(creader.asset().mipTailFirstLevel == 1);
    std::vector<std::uint8_t> face5;
    CYTEXYR_CHECK(creader.readMip(5, 0, face5).ok());
    CYTEXYR_CHECK(std::memcmp(face5.data(), cooked.image.data(5, 0).data(), face5.size()) == 0);
}

/// Toy reversible codec (byte-wise XOR + length prefix) standing in for CyFold::Texture.
class XorCompressor final : public ITileCompressor, public ITileDecompressor {
public:
    [[nodiscard]] PayloadCodec codec() const noexcept override {
        return PayloadCodec::custom;
    }
    [[nodiscard]] Status compress(std::span<const std::uint8_t> raw, std::vector<std::uint8_t>& out) override {
        out.resize(raw.size() + 4);
        const auto n = static_cast<std::uint32_t>(raw.size());
        std::memcpy(out.data(), &n, 4);
        for (std::size_t i = 0; i < raw.size(); ++i) {
            out[4 + i] = static_cast<std::uint8_t>(raw[i] ^ 0x5Au);
        }
        return Status::success();
    }
    [[nodiscard]] Status decompress(std::span<const std::uint8_t> stored, std::span<std::uint8_t> out) override {
        std::uint32_t n = 0;
        std::memcpy(&n, stored.data(), 4);
        if (n != out.size() || stored.size() != n + 4u) {
            return Status(StatusCode::corruptData, "xor payload size");
        }
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = static_cast<std::uint8_t>(stored[4 + i] ^ 0x5Au);
        }
        return Status::success();
    }
};

void testTileCompressorPlumbing() {
    CookedTexture cooked;
    CYTEXYR_CHECK(cookTexture(makeAlbedo(256, 256, false), {}, cooked).ok());
    XorCompressor xorCodec;
    ThreadPoolJobSystem pool(4);
    CytexWriteOptions wo;
    wo.compressor = &xorCodec;
    wo.jobs = &pool;
    std::vector<std::uint8_t> file;
    CYTEXYR_CHECK(writeCytex(cooked.image, wo, file).ok());
    MemoryReadSource mem(file.data(), file.size());
    CytexReader noCodec;
    CYTEXYR_CHECK(noCodec.open(mem).code() == StatusCode::unsupported);
    CytexReader reader;
    CYTEXYR_CHECK(reader.open(mem, &xorCodec).ok());
    CYTEXYR_CHECK(reader.asset().codec == PayloadCodec::custom);
    for (std::uint32_t m = 0; m < reader.asset().mipCount; ++m) {
        std::vector<std::uint8_t> mip;
        CYTEXYR_CHECK(reader.readMip(0, m, mip).ok());
        CYTEXYR_CHECK(std::memcmp(mip.data(), cooked.image.data(0, m).data(), mip.size()) == 0);
        CYTEXYR_CHECK(reader.asset().mipEntry(0, m).storedSize == mip.size() + 4);
    }
    CYTEXYR_CHECK(reader.verifyContentHash().ok());
}

void testAstc() {
    if (!isAstcEncoderAvailable()) {
        std::printf("  ASTC backend not built (CYTEXYR_ENABLE_ASTC=OFF): skipped\n");
        CYTEXYR_CHECK(!canEncodeFormat(PixelFormat::astc4x4Srgb));
        return;
    }
    const Image albedo = makeAlbedo(128, 128, false);
    const QualityResult q4 = encodeAndMeasure(albedo, PixelFormat::astc4x4Srgb, 0x7);
    const QualityResult q6 = encodeAndMeasure(albedo, PixelFormat::astc6x6Srgb, 0x7);
    const QualityResult q8 = encodeAndMeasure(albedo, PixelFormat::astc8x8Unorm, 0x7);
    std::printf("  ASTC 4x4 %.2f dB, 6x6 %.2f dB, 8x8 %.2f dB\n", q4.psnr, q6.psnr, q8.psnr);
    CYTEXYR_CHECK(q4.psnr > 38.0 && q6.psnr > 33.0 && q8.psnr > 30.0);
    CYTEXYR_CHECK(q4.psnr >= q6.psnr && q6.psnr >= q8.psnr);
    TexCookSettings mobile;
    mobile.platform = TargetPlatform::android;
    CookedTexture c;
    CYTEXYR_CHECK(cookTexture(albedo, mobile, c).ok());
    CYTEXYR_CHECK(c.image.format() == PixelFormat::astc4x4Srgb);
    std::vector<std::uint8_t> ktx;
    CYTEXYR_CHECK(saveImageToMemory(c.image, ImageFileFormat::ktx2, ktx).ok());
    Image hdr = makeHdr(64, 32, false);
    const QualityResult qh = encodeAndMeasure(hdr, PixelFormat::astc4x4Float, 0x7);
    (void)qh;
    std::vector<std::uint8_t> blocks;
    CYTEXYR_CHECK(encodeSurface(hdr.pixelsF(), 64, 32, PixelFormat::astc4x4Float, {}, blocks).ok());
    std::vector<float> dec;
    CYTEXYR_CHECK(decodeSurface(blocks.data(), blocks.size(), 64, 32, PixelFormat::astc4x4Float, dec).ok());
    const double lr = logRmse(hdr.pixelsF(), dec.data(), 64 * 32);
    std::printf("  ASTC 4x4 HDR log2 RMSE %.4f\n", lr);
    CYTEXYR_CHECK(lr < 0.1);
}

} // namespace

int main() {
    testLdrQuality();
    testNormalBc5();
    testBc6h();
    testDeterminism();
    testFormatSelectionAndCooker();
    testCytexRoundTrip();
    testTileCompressorPlumbing();
    testAstc();
    return cytexyr::test::finish("cytexyr_block_encode_quality_regression");
}
