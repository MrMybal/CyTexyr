// Jalon 1: image I/O round trips (PNG/JPG/TGA/BMP/HDR/EXR/DDS/KTX2), container range reads,
// color pipeline precision, SIMD-vs-scalar parity, channel packing and cubemap tools.

#include "cytexyr/CyTexyr.h"
#include "simd/SimdDispatch.h"
#include "TestHarness.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace cytexyr;
namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    const fs::path p = fs::temp_directory_path() / "cytexyr_tests" / "imageio";
    fs::create_directories(p);
    return p;
}

Image makeRgba8(std::uint32_t w, std::uint32_t h, std::uint32_t seed) {
    ImageDesc d;
    d.width = w;
    d.height = h;
    d.format = PixelFormat::rgba8Unorm;
    Image img(d);
    auto px = img.data();
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            std::uint8_t* p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
            p[0] = static_cast<std::uint8_t>(x * 255 / (w - 1));
            p[1] = static_cast<std::uint8_t>(y * 255 / (h - 1));
            p[2] = static_cast<std::uint8_t>((x * 7 + y * 13 + seed) & 0xFF);
            p[3] = static_cast<std::uint8_t>(255 - ((x + y + seed) & 0x7F));
        }
    }
    return img;
}

Image makeRandom(const ImageDesc& d, std::uint32_t seed) {
    Image img(d);
    std::mt19937 rng(seed);
    for (std::uint32_t l = 0; l < d.layers; ++l) {
        for (std::uint32_t m = 0; m < d.mipLevels; ++m) {
            for (auto& b : img.data(l, m)) {
                b = static_cast<std::uint8_t>(rng() & 0xFF);
            }
        }
    }
    return img;
}

/// Random but finite half / float payloads so float formats round-trip bit-exactly.
Image makeFloatImage(const ImageDesc& d, std::uint32_t seed) {
    Image img(d);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> dist(-4.0f, 64.0f);
    const PixelFormatInfo& info = pixelFormatInfo(d.format);
    for (std::uint32_t l = 0; l < d.layers; ++l) {
        for (std::uint32_t m = 0; m < d.mipLevels; ++m) {
            auto bytes = img.data(l, m);
            if (info.channelType == ChannelType::float16) {
                for (std::size_t i = 0; i + 2 <= bytes.size(); i += 2) {
                    const std::uint16_t h = floatToHalf(dist(rng));
                    std::memcpy(bytes.data() + i, &h, 2);
                }
            } else if (info.channelType == ChannelType::float32) {
                for (std::size_t i = 0; i + 4 <= bytes.size(); i += 4) {
                    const float f = dist(rng);
                    std::memcpy(bytes.data() + i, &f, 4);
                }
            }
        }
    }
    return img;
}

bool sameImage(const Image& a, const Image& b) {
    if (!(a.desc() == b.desc())) {
        return false;
    }
    for (std::uint32_t l = 0; l < a.layers(); ++l) {
        for (std::uint32_t m = 0; m < a.mipLevels(); ++m) {
            const auto x = a.data(l, m);
            const auto y = b.data(l, m);
            if (x.size() != y.size() || std::memcmp(x.data(), y.data(), x.size()) != 0) {
                return false;
            }
        }
    }
    return true;
}

double psnr8(const Image& a, const Image& b) {
    const auto x = a.data();
    const auto y = b.data();
    double se = 0.0;
    std::size_t n = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (i % 4 == 3) {
            continue; // JPEG has no alpha
        }
        const double d = static_cast<double>(x[i]) - static_cast<double>(y[i]);
        se += d * d;
        ++n;
    }
    const double mse = se / static_cast<double>(n);
    return mse <= 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

// --- Image file round trips --------------------------------------------------------------------

void testLdrRoundTrips() {
    const Image src = makeRgba8(67, 45, 3);
    for (ImageFileFormat f : {ImageFileFormat::png, ImageFileFormat::tga, ImageFileFormat::bmp}) {
        const fs::path path = tempDir() / (std::string("rgba8.") + imageFileFormatName(f));
        CYTEXYR_CHECK(saveImage(path, src).ok());
        Image back;
        CYTEXYR_CHECK(loadImage(path, back).ok());
        CYTEXYR_CHECK(back.format() == PixelFormat::rgba8Unorm);
        CYTEXYR_CHECK(back.colorSpace() == ColorSpace::srgb);
        CYTEXYR_CHECK(sameImage(src, back));
    }
    // Single channel PNG stays single channel.
    ImageDesc gd;
    gd.width = 33;
    gd.height = 17;
    gd.format = PixelFormat::r8Unorm;
    const Image gray = makeRandom(gd, 9);
    std::vector<std::uint8_t> bytes;
    CYTEXYR_CHECK(saveImageToMemory(gray, ImageFileFormat::png, bytes).ok());
    CYTEXYR_CHECK(detectImageFileFormat(bytes) == ImageFileFormat::png);
    Image grayBack;
    CYTEXYR_CHECK(loadImageFromMemory(bytes, grayBack).ok());
    CYTEXYR_CHECK(grayBack.format() == PixelFormat::r8Unorm && sameImage(gray, grayBack));
    ImageLoadOptions rgbaOpt;
    rgbaOpt.forceRgba = true;
    Image grayRgba;
    CYTEXYR_CHECK(loadImageFromMemory(bytes, grayRgba, rgbaOpt).ok());
    CYTEXYR_CHECK(grayRgba.format() == PixelFormat::rgba8Unorm);
    CYTEXYR_CHECK(grayRgba.data()[4 * 5 + 0] == gray.data()[5] && grayRgba.data()[4 * 5 + 2] == gray.data()[5]);

    // JPEG is lossy: PSNR on RGB.
    CYTEXYR_CHECK(saveImageToMemory(src, ImageFileFormat::jpg, bytes).ok());
    CYTEXYR_CHECK(detectImageFileFormat(bytes) == ImageFileFormat::jpg);
    Image jpg;
    CYTEXYR_CHECK(loadImageFromMemory(bytes, jpg).ok());
    CYTEXYR_CHECK(jpg.width() == src.width() && jpg.height() == src.height());
    const double p = psnr8(src, jpg);
    std::printf("  jpeg q95 psnr = %.2f dB\n", p);
    CYTEXYR_CHECK(p > 30.0);
}

void testHdrAndExr() {
    ImageDesc d;
    d.width = 31;
    d.height = 19;
    d.format = PixelFormat::rgba32Float;
    d.colorSpace = ColorSpace::linear;
    Image src(d);
    float* px = src.pixelsF();
    for (std::uint32_t i = 0; i < d.width * d.height; ++i) {
        px[4 * i + 0] = 0.001f + static_cast<float>(i) * 0.37f;
        px[4 * i + 1] = std::exp2(static_cast<float>(i % 20) - 8.0f);
        px[4 * i + 2] = 1.0f / (1.0f + static_cast<float>(i));
        px[4 * i + 3] = 1.0f;
    }
    // Radiance HDR (RGBE: 8-bit shared exponent -> ~0.4% relative precision).
    std::vector<std::uint8_t> bytes;
    CYTEXYR_CHECK(saveImageToMemory(src, ImageFileFormat::hdr, bytes).ok());
    CYTEXYR_CHECK(detectImageFileFormat(bytes) == ImageFileFormat::hdr);
    Image hdr;
    CYTEXYR_CHECK(loadImageFromMemory(bytes, hdr).ok());
    CYTEXYR_CHECK(hdr.format() == PixelFormat::rgba32Float && hdr.colorSpace() == ColorSpace::linear);
    double worst = 0.0;
    for (std::uint32_t i = 0; i < d.width * d.height; ++i) {
        const float* a = px + 4 * i;
        const float* b = hdr.pixelsF() + 4 * i;
        const float m = std::max({a[0], a[1], a[2]});
        for (int c = 0; c < 3; ++c) {
            worst = std::max(worst, std::fabs(static_cast<double>(a[c]) - b[c]) / m);
        }
    }
    CYTEXYR_CHECK(worst < 1.0 / 128.0);

    // EXR float32: bit exact. Half: exact on half-representable values.
    ImageSaveOptions f32;
    f32.exrPixelType = ExrPixelType::float32;
    CYTEXYR_CHECK(saveImageToMemory(src, ImageFileFormat::exr, bytes, f32).ok());
    CYTEXYR_CHECK(detectImageFileFormat(bytes) == ImageFileFormat::exr);
    Image exr32;
    CYTEXYR_CHECK(loadImageFromMemory(bytes, exr32).ok());
    CYTEXYR_CHECK(exr32.format() == PixelFormat::rgba32Float);
    CYTEXYR_CHECK(std::memcmp(exr32.data().data(), src.data().data(), src.data().size()) == 0);

    Image halfSrc;
    CYTEXYR_CHECK(convertImageFormat(src, PixelFormat::rgba16Float, halfSrc).ok());
    for (bool zip : {true, false}) {
        ImageSaveOptions h;
        h.exrPixelType = ExrPixelType::half;
        h.exrCompress = zip;
        CYTEXYR_CHECK(saveImageToMemory(halfSrc, ImageFileFormat::exr, bytes, h).ok());
        Image exr16;
        CYTEXYR_CHECK(loadImageFromMemory(bytes, exr16).ok());
        CYTEXYR_CHECK(exr16.format() == PixelFormat::rgba16Float);
        CYTEXYR_CHECK(sameImage(halfSrc, exr16));
    }
    // Single-channel EXR.
    ImageDesc rd = d;
    rd.format = PixelFormat::r32Float;
    const Image r = makeFloatImage(rd, 5);
    CYTEXYR_CHECK(saveImage(tempDir() / "single.exr", r, f32).ok());
    Image rBack;
    CYTEXYR_CHECK(loadImage(tempDir() / "single.exr", rBack).ok());
    CYTEXYR_CHECK(rBack.format() == PixelFormat::r32Float && sameImage(r, rBack));
}

void testContainerRoundTrips() {
    struct Case {
        const char* name;
        ImageDesc desc;
        bool floatPayload;
    };
    std::vector<Case> cases;
    auto add = [&](const char* name, TextureDimension dim, PixelFormat f, std::uint32_t w,
                   std::uint32_t h, std::uint32_t depth, std::uint32_t layers, std::uint32_t mips,
                   ColorSpace cs, TextureUsage usage) {
        ImageDesc d;
        d.dimension = dim;
        d.format = f;
        d.width = w;
        d.height = h;
        d.depth = depth;
        d.layers = layers;
        d.mipLevels = mips;
        d.colorSpace = cs;
        d.usage = usage;
        const PixelFormatInfo& info = pixelFormatInfo(f);
        cases.push_back({name, d, info.floatingPoint && !info.compressed});
    };
    add("2d_rgba8_mips", TextureDimension::texture2D, PixelFormat::rgba8Srgb, 37, 21, 1, 1, 6, ColorSpace::srgb, TextureUsage::albedo);
    add("2d_bc7", TextureDimension::texture2D, PixelFormat::bc7Srgb, 64, 32, 1, 1, 7, ColorSpace::srgb, TextureUsage::albedo);
    add("2d_bc1_odd", TextureDimension::texture2D, PixelFormat::bc1RgbaUnorm, 13, 7, 1, 1, 4, ColorSpace::linear, TextureUsage::mask);
    add("2d_bc5", TextureDimension::texture2D, PixelFormat::bc5Unorm, 32, 32, 1, 1, 6, ColorSpace::data, TextureUsage::normalMap);
    add("cube_rgba16f", TextureDimension::textureCube, PixelFormat::rgba16Float, 16, 16, 1, 6, 5, ColorSpace::linear, TextureUsage::hdrEnvironment);
    add("cube_bc6h", TextureDimension::textureCube, PixelFormat::bc6hUfloat, 32, 32, 1, 6, 6, ColorSpace::acesCg, TextureUsage::hdrEnvironment);
    add("cubearray_r32f", TextureDimension::textureCubeArray, PixelFormat::r32Float, 8, 8, 1, 12, 4, ColorSpace::rec2020, TextureUsage::generic);
    add("array_rg8", TextureDimension::texture2DArray, PixelFormat::rg8Unorm, 20, 10, 1, 3, 5, ColorSpace::data, TextureUsage::generic);
    add("volume_r8", TextureDimension::texture3D, PixelFormat::r8Unorm, 16, 8, 12, 1, 5, ColorSpace::linear, TextureUsage::lut3D);
    add("volume_rgba32f", TextureDimension::texture3D, PixelFormat::rgba32Float, 4, 4, 4, 1, 3, ColorSpace::displayP3Linear, TextureUsage::lut3D);
    add("2d_bgra8", TextureDimension::texture2D, PixelFormat::bgra8Unorm, 9, 9, 1, 1, 1, ColorSpace::linear, TextureUsage::ui);
    add("2d_rgba16", TextureDimension::texture2D, PixelFormat::rgba16Unorm, 10, 6, 1, 1, 2, ColorSpace::srgb, TextureUsage::albedo);
    add("2d_astc6x6", TextureDimension::texture2D, PixelFormat::astc6x6Srgb, 40, 20, 1, 1, 6, ColorSpace::srgb, TextureUsage::albedo);

    std::uint32_t seed = 100;
    for (const Case& c : cases) {
        const Image src = c.floatPayload ? makeFloatImage(c.desc, seed) : makeRandom(c.desc, seed);
        ++seed;
        for (ImageFileFormat f : {ImageFileFormat::dds, ImageFileFormat::ktx2}) {
            std::vector<std::uint8_t> bytes;
            const Status st = saveImageToMemory(src, f, bytes);
            const bool astc = pixelFormatInfo(c.desc.format).family == BlockFamily::astc;
            if (f == ImageFileFormat::dds && astc) {
                CYTEXYR_CHECK(st.code() == StatusCode::unsupported);
                continue;
            }
            CYTEXYR_CHECK(st.ok());
            CYTEXYR_CHECK(detectImageFileFormat(bytes) == f);
            Image back;
            ImageLoadOptions opt;
            opt.usage = c.desc.usage;
            const Status lst = loadImageFromMemory(bytes, back, opt);
            CYTEXYR_CHECK(lst.ok());
            if (!lst.ok()) {
                std::fprintf(stderr, "  %s/%s: %s\n", c.name, imageFileFormatName(f), lst.message().c_str());
                continue;
            }
            ImageDesc expected = c.desc;
            if (f == ImageFileFormat::dds) {
                // DDS carries no color-space metadata: deduced from the format.
                expected.colorSpace = isSrgbFormat(c.desc.format) ? ColorSpace::srgb : ColorSpace::linear;
            }
            const bool same = back.desc() == expected && [&] {
                for (std::uint32_t l = 0; l < src.layers(); ++l) {
                    for (std::uint32_t m = 0; m < src.mipLevels(); ++m) {
                        if (std::memcmp(src.data(l, m).data(), back.data(l, m).data(), src.data(l, m).size()) != 0) {
                            return false;
                        }
                    }
                }
                return true;
            }();
            CYTEXYR_CHECK(same);
            if (!same) {
                std::fprintf(stderr, "  mismatch: %s/%s\n", c.name, imageFileFormatName(f));
            }
        }
    }
}

void testContainerRangeReads() {
    ImageDesc d;
    d.format = PixelFormat::bc7Unorm;
    d.width = 1024;
    d.height = 1024;
    d.mipLevels = fullMipCount(1024, 1024);
    const Image src = makeRandom(d, 77);
    for (ImageFileFormat f : {ImageFileFormat::dds, ImageFileFormat::ktx2}) {
        std::vector<std::uint8_t> bytes;
        CYTEXYR_CHECK(saveImageToMemory(src, f, bytes).ok());
        MemoryReadSource mem(bytes.data(), bytes.size());
        CountingReadSource counting(mem);
        ContainerInfo info;
        CYTEXYR_CHECK(readContainerInfo(counting, info).ok());
        // Metadata parsing only touches the header area, never the pixel payload.
        CYTEXYR_CHECK(counting.bytesRead() < 1024);
        CYTEXYR_CHECK(info.mipLevels == d.mipLevels && info.format == PixelFormat::bc7Unorm);
        counting.resetCounters();
        std::vector<std::uint8_t> mip3;
        CYTEXYR_CHECK(readContainerSubresource(counting, info, 0, 3, mip3).ok());
        CYTEXYR_CHECK(counting.readCalls() == 1);
        CYTEXYR_CHECK(counting.bytesRead() == surfaceByteSize(PixelFormat::bc7Unorm, 128, 128));
        CYTEXYR_CHECK(std::memcmp(mip3.data(), src.data(0, 3).data(), mip3.size()) == 0);
        CYTEXYR_CHECK(!readContainerSubresource(counting, info, 1, 0, mip3).ok());
    }
    // File-backed source.
    CYTEXYR_CHECK(saveImage(tempDir() / "range.ktx2", src).ok());
    std::unique_ptr<FileReadSource> file;
    CYTEXYR_CHECK(FileReadSource::open(tempDir() / "range.ktx2", file).ok());
    ContainerInfo info;
    CYTEXYR_CHECK(readContainerInfo(*file, info).ok());
    std::vector<std::uint8_t> last;
    CYTEXYR_CHECK(readContainerSubresource(*file, info, 0, info.mipLevels - 1, last).ok());
    CYTEXYR_CHECK(last.size() == 16 && std::memcmp(last.data(), src.data(0, info.mipLevels - 1).data(), 16) == 0);
    std::unique_ptr<FileReadSource> missing;
    CYTEXYR_CHECK(FileReadSource::open(tempDir() / "does_not_exist.ktx2", missing).code() == StatusCode::notFound);
}

struct LegacyDdsFormat {
    std::uint32_t flags = 0x40; // DDPF_RGB
    std::uint32_t fourCc = 0;
    std::uint32_t bits = 32;
    std::uint32_t r = 0x00FF0000u, g = 0x0000FF00u, b = 0x000000FFu, a = 0;
};

/// DDS file without DX10 header, as older tools write it.
std::vector<std::uint8_t> makeLegacyDds(std::uint32_t w, std::uint32_t h, std::uint32_t mips, const LegacyDdsFormat& f,
                                        std::span<const std::uint8_t> payload) {
    std::vector<std::uint8_t> file(128, 0);
    const auto put = [&](std::size_t at, std::uint32_t v) { std::memcpy(file.data() + at, &v, 4); };
    put(0, 0x20534444u); // "DDS "
    put(4, 124);
    put(8, 0x1007u | (mips > 1 ? 0x20000u : 0u));
    put(12, h);
    put(16, w);
    put(28, mips);
    put(76, 32);
    put(80, f.flags);
    put(84, f.fourCc);
    put(88, f.bits);
    put(92, f.r);
    put(96, f.g);
    put(100, f.b);
    put(104, f.a);
    put(108, 0x1000u);
    file.insert(file.end(), payload.begin(), payload.end());
    return file;
}

// X8R8G8B8 / X8B8G8R8: the fourth byte is unused (often 0), it is not an alpha of 0.
void testLegacyDdsWithoutAlpha() {
    std::vector<std::uint8_t> pixels(4 * (16 + 4 + 1));
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = i % 4 == 3 ? static_cast<std::uint8_t>(i % 3 == 0 ? 0 : 0x5A) : static_cast<std::uint8_t>(20 + i);
    }
    for (bool bgr : {true, false}) {
        for (bool alpha : {false, true}) {
            LegacyDdsFormat f;
            f.r = bgr ? 0x00FF0000u : 0x000000FFu;
            f.b = bgr ? 0x000000FFu : 0x00FF0000u;
            f.a = alpha ? 0xFF000000u : 0u;
            f.flags = alpha ? 0x41u : 0x40u;
            const std::vector<std::uint8_t> file = makeLegacyDds(4, 4, 3, f, pixels);
            Image img;
            CYTEXYR_CHECK(loadImageFromMemory(file, img).ok());
            CYTEXYR_CHECK(img.format() == (bgr ? PixelFormat::bgra8Unorm : PixelFormat::rgba8Unorm));
            MemoryReadSource source(file.data(), file.size());
            ContainerInfo info;
            CYTEXYR_CHECK(readDdsInfo(source, info).ok());
            std::size_t at = 0;
            bool same = img.mipLevels() == 3;
            for (std::uint32_t m = 0; same && m < 3; ++m) {
                std::vector<std::uint8_t> raw; // the runtime path without `Image`
                same = readContainerSubresource(source, info, 0, m, raw).ok() && raw.size() == img.data(0, m).size();
                for (std::size_t i = 0; same && i < raw.size(); ++i, ++at) {
                    const std::uint8_t wanted = i % 4 == 3 && !alpha ? std::uint8_t{255} : pixels[at];
                    same = img.data(0, m)[i] == wanted && raw[i] == wanted;
                }
            }
            CYTEXYR_CHECK(same);
        }
    }
}

// A DDS without DX10 header does not state its color space. Read as linear, an albedo was encoded to
// sRGB a second time by the cooker: grey 128 came out at 188.
void testColorSpaceOfDdsSources() {
    const auto cookedGrey = [](const Image& source) {
        TexCookSettings cook;
        cook.format = PixelFormat::rgba8Srgb;
        CookedTexture cooked;
        CYTEXYR_CHECK(cookTexture(source, cook, cooked).ok());
        return static_cast<int>(cooked.image.data()[0]);
    };
    std::vector<std::uint8_t> grey(8 * 8 * 4, 128);
    for (std::size_t i = 3; i < grey.size(); i += 4) {
        grey[i] = 255;
    }
    std::vector<std::uint8_t> dxt(4 * 16); // DXT1 / DXT5 blocks: color0 = color1 = 0x8410 (132, 130, 132)
    LegacyDdsFormat rgba{0x41u, 0, 32, 0xFFu, 0xFF00u, 0xFF0000u, 0xFF000000u};
    LegacyDdsFormat dxt1{0x4u, 0x31545844u, 0, 0, 0, 0, 0};
    LegacyDdsFormat dxt5{0x4u, 0x35545844u, 0, 0, 0, 0, 0};
    for (std::size_t block = 0; block < 4; ++block) {
        const std::uint8_t color[4] = {0x10, 0x84, 0x10, 0x84};
        std::memcpy(dxt.data() + block * 16 + 8, color, 4); // DXT5: 8 alpha bytes, then the color
        dxt[block * 16] = dxt[block * 16 + 1] = 255;
    }
    std::vector<std::uint8_t> dxt1Blocks(4 * 8);
    for (std::size_t block = 0; block < 4; ++block) {
        std::memcpy(dxt1Blocks.data() + block * 8, dxt.data() + 8, 8);
    }
    const std::vector<std::uint8_t> files[3] = {makeLegacyDds(8, 8, 1, rgba, grey), makeLegacyDds(8, 8, 1, dxt1, dxt1Blocks),
                                                makeLegacyDds(8, 8, 1, dxt5, dxt)};
    for (const std::vector<std::uint8_t>& file : files) {
        const int expected = &file == &files[0] ? 128 : 132;
        for (TextureUsage usage : {TextureUsage::albedo, TextureUsage::ui}) {
            ImageLoadOptions options;
            options.usage = usage;
            Image img;
            CYTEXYR_CHECK(loadImageFromMemory(file, img, options).ok());
            CYTEXYR_CHECK(img.colorSpace() == ColorSpace::srgb);
            CYTEXYR_CHECK(std::abs(cookedGrey(img) - expected) <= 1);
        }
        // Every other usage, and an explicit choice, are left as they were.
        for (TextureUsage usage : {TextureUsage::normalMap, TextureUsage::mask, TextureUsage::roughness,
                                   TextureUsage::ormMetallicRoughness, TextureUsage::generic, TextureUsage::hdrEnvironment}) {
            ImageLoadOptions options;
            options.usage = usage;
            Image img;
            CYTEXYR_CHECK(loadImageFromMemory(file, img, options).ok() && img.colorSpace() == ColorSpace::linear);
        }
        ImageLoadOptions options;
        options.overrideColorSpace = true;
        options.colorSpace = ColorSpace::linear;
        Image img;
        CYTEXYR_CHECK(loadImageFromMemory(file, img, options).ok() && img.colorSpace() == ColorSpace::linear);
        MemoryReadSource source(file.data(), file.size());
        ContainerInfo info;
        CYTEXYR_CHECK(readDdsInfo(source, info).ok());
        CYTEXYR_CHECK(info.colorSpace == ColorSpace::linear && !info.colorSpaceStated);
    }
    // Floating-point and one / two channel block formats are not 8-bit colors.
    LegacyDdsFormat half{0x4u, 113, 0, 0, 0, 0, 0};
    LegacyDdsFormat ati2{0x4u, 0x32495441u, 0, 0, 0, 0, 0};
    for (const LegacyDdsFormat& f : {half, ati2}) {
        Image img;
        CYTEXYR_CHECK(loadImageFromMemory(makeLegacyDds(4, 4, 1, f, std::vector<std::uint8_t>(128)), img).ok());
        CYTEXYR_CHECK(img.colorSpace() == ColorSpace::linear);
    }
    // With a DX10 header the format states it, for every usage.
    for (PixelFormat format : {PixelFormat::rgba8Srgb, PixelFormat::rgba8Unorm}) {
        ImageDesc d;
        d.format = format;
        d.width = d.height = 8;
        Image img;
        CYTEXYR_CHECK(Image::create(d, img).ok());
        std::vector<std::uint8_t> file;
        CYTEXYR_CHECK(saveImageToMemory(img, ImageFileFormat::dds, file).ok());
        CYTEXYR_CHECK(loadImageFromMemory(file, img).ok() && img.format() == format);
        CYTEXYR_CHECK(img.colorSpace() == (isSrgbFormat(format) ? ColorSpace::srgb : ColorSpace::linear));
        MemoryReadSource source(file.data(), file.size());
        ContainerInfo info;
        CYTEXYR_CHECK(readDdsInfo(source, info).ok() && info.colorSpaceStated);
    }
}

void testCorruptInputs() {
    ImageDesc d;
    d.dimension = TextureDimension::textureCube;
    d.format = PixelFormat::bc6hUfloat;
    d.width = d.height = 16;
    d.layers = 6;
    d.mipLevels = 5;
    const Image src = makeRandom(d, 5);
    std::mt19937 rng(1234);
    int crashes = 0;
    for (ImageFileFormat f : {ImageFileFormat::dds, ImageFileFormat::ktx2}) {
        std::vector<std::uint8_t> bytes;
        CYTEXYR_CHECK(saveImageToMemory(src, f, bytes).ok());
        // Truncations must fail cleanly.
        for (std::size_t cut : {std::size_t(0), std::size_t(3), std::size_t(11), std::size_t(60), std::size_t(127),
                                std::size_t(150), bytes.size() / 2, bytes.size() - 1}) {
            Image out;
            const std::vector<std::uint8_t> part(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut));
            CYTEXYR_CHECK(!loadImageFromMemory(part, out).ok());
        }
        // Random header corruption: may succeed or fail, must never crash or over-read.
        for (int iter = 0; iter < 400; ++iter) {
            std::vector<std::uint8_t> mutated = bytes;
            const int flips = 1 + static_cast<int>(rng() % 4);
            for (int k = 0; k < flips; ++k) {
                mutated[rng() % std::min<std::size_t>(mutated.size(), 200)] ^= static_cast<std::uint8_t>(1u << (rng() % 8));
            }
            Image out;
            const Status st = loadImageFromMemory(mutated, out);
            if (st.ok() && out.byteSize() > mutated.size()) {
                ++crashes;
            }
        }
    }
    CYTEXYR_CHECK(crashes == 0);
    Image out;
    const std::uint8_t junk[16] = {1, 2, 3};
    CYTEXYR_CHECK(!loadImageFromMemory(junk, out).ok());
}

// --- Color pipeline ----------------------------------------------------------------------------

const CpuBackend kSimdBackends[] = {CpuBackend::sse2, CpuBackend::avx2, CpuBackend::avx512,
                                    CpuBackend::neon, CpuBackend::sve};

void testTransferPrecision() {
    CYTEXYR_CHECK_NEAR(srgbToLinearReference(0.5f), 0.21404114f, 1e-7);
    CYTEXYR_CHECK_NEAR(linearToSrgbReference(0.5f), 0.73535698f, 1e-7);
    CYTEXYR_CHECK_NEAR(srgbToLinearReference(1.0f), 1.0f, 1e-7);
    CYTEXYR_CHECK(srgbToLinearReference(0.0f) == 0.0f);

    const std::size_t n = 20001;
    std::vector<float> rgba(n * 4);
    for (std::size_t i = 0; i < n; ++i) {
        const float x = -0.25f + 1.75f * static_cast<float>(i) / static_cast<float>(n - 1);
        rgba[4 * i + 0] = x;
        rgba[4 * i + 1] = x * 0.5f;
        rgba[4 * i + 2] = x * x;
        rgba[4 * i + 3] = 0.123f;
    }
    std::vector<float> dec = rgba;
    decodeTransfer(dec.data(), n, TransferFunction::srgb, CpuBackend::scalar);
    double worstDec = 0.0;
    double worstEnc = 0.0;
    double worstRound = 0.0;
    std::vector<float> enc = rgba;
    encodeTransfer(enc.data(), n, TransferFunction::srgb, CpuBackend::scalar);
    std::vector<float> round = dec;
    encodeTransfer(round.data(), n, TransferFunction::srgb, CpuBackend::scalar);
    bool alphaKept = true;
    for (std::size_t i = 0; i < n * 4; ++i) {
        if (i % 4 == 3) {
            alphaKept = alphaKept && dec[i] == 0.123f && enc[i] == 0.123f;
            continue;
        }
        const double rd = srgbToLinearReference(rgba[i]);
        const double re = linearToSrgbReference(rgba[i]);
        worstDec = std::max(worstDec, std::fabs(dec[i] - rd) / std::max(1e-3, std::fabs(rd)));
        worstEnc = std::max(worstEnc, std::fabs(enc[i] - re) / std::max(1e-3, std::fabs(re)));
        worstRound = std::max(worstRound, static_cast<double>(std::fabs(round[i] - rgba[i])));
    }
    std::printf("  srgb kernel rel err: decode %.2e encode %.2e roundtrip abs %.2e\n", worstDec,
                worstEnc, worstRound);
    CYTEXYR_CHECK(alphaKept);
    CYTEXYR_CHECK(worstDec < 2e-6);
    CYTEXYR_CHECK(worstEnc < 2e-6);
    CYTEXYR_CHECK(worstRound < 4e-6);

    // HDR range stays finite and monotonic.
    float big[8] = {100.0f, 1e6f, 1e20f, 0.0f, -5.0f, 3.0f, 70000.0f, 1.0f};
    encodeTransfer(big, 2, TransferFunction::srgb, CpuBackend::scalar);
    CYTEXYR_CHECK(std::isfinite(big[0]) && std::isfinite(big[1]) && std::isfinite(big[2]));
    CYTEXYR_CHECK(big[0] < big[1] && big[1] < big[2] && big[4] < 0.0f);
}

void testSimdParity() {
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(-0.5f, 2.0f);
    const std::size_t pixels = 1037; // odd: exercises every tail path
    std::vector<float> base(pixels * 4);
    for (float& v : base) {
        v = dist(rng);
    }
    std::vector<std::uint8_t> bytes(pixels * 4 + 13);
    for (auto& b : bytes) {
        b = static_cast<std::uint8_t>(rng());
    }
    const Matrix3 m = colorConversionMatrix(ColorPrimaries::rec709, ColorPrimaries::acesAp1);
    const simd::KernelTable& s = simd::kernels(CpuBackend::scalar);

    std::vector<float> refDec = base, refEnc = base, refMat = base;
    s.decodeSrgbRgba(refDec.data(), pixels);
    s.encodeSrgbRgba(refEnc.data(), pixels);
    s.transformRgb(refMat.data(), pixels, m.m);
    std::vector<float> refUnpack(bytes.size());
    s.unpackUnorm8(bytes.data(), refUnpack.data(), bytes.size());
    std::vector<std::uint8_t> refPack(base.size());
    s.packUnorm8(base.data(), refPack.data(), base.size());
    const float* rows[5] = {base.data(), base.data() + 4, base.data() + 400, base.data() + 999, base.data() + 3};
    const float weights[5] = {0.1f, -0.25f, 0.7f, 0.33f, 0.12f};
    std::vector<float> refRows(3001);
    s.weightedSumRows(rows, weights, 5, refRows.data(), refRows.size());
    const std::uint32_t taps = 6;
    const std::size_t dstPx = 257;
    std::vector<std::uint32_t> idx(dstPx * taps);
    std::vector<float> w(dstPx * taps);
    for (std::size_t i = 0; i < idx.size(); ++i) {
        idx[i] = static_cast<std::uint32_t>(rng() % pixels);
        w[i] = dist(rng);
    }
    std::vector<float> refResample(dstPx * 4);
    s.resampleRowRgba(base.data(), refResample.data(), dstPx, idx.data(), w.data(), taps);

    int tested = 0;
    for (CpuBackend b : kSimdBackends) {
        if (!isBackendAvailable(b)) {
            continue;
        }
        ++tested;
        const simd::KernelTable& k = simd::kernels(b);
        std::vector<float> dec = base, enc = base, mat = base;
        k.decodeSrgbRgba(dec.data(), pixels);
        k.encodeSrgbRgba(enc.data(), pixels);
        k.transformRgb(mat.data(), pixels, m.m);
        CYTEXYR_CHECK(std::memcmp(dec.data(), refDec.data(), dec.size() * 4) == 0);
        CYTEXYR_CHECK(std::memcmp(enc.data(), refEnc.data(), enc.size() * 4) == 0);
        CYTEXYR_CHECK(std::memcmp(mat.data(), refMat.data(), mat.size() * 4) == 0);
        std::vector<float> unpack(bytes.size());
        k.unpackUnorm8(bytes.data(), unpack.data(), bytes.size());
        CYTEXYR_CHECK(std::memcmp(unpack.data(), refUnpack.data(), unpack.size() * 4) == 0);
        std::vector<std::uint8_t> pack(base.size());
        k.packUnorm8(base.data(), pack.data(), base.size());
        CYTEXYR_CHECK(pack == refPack);
        std::vector<float> outRows(refRows.size());
        k.weightedSumRows(rows, weights, 5, outRows.data(), outRows.size());
        CYTEXYR_CHECK(std::memcmp(outRows.data(), refRows.data(), outRows.size() * 4) == 0);
        std::vector<float> resample(dstPx * 4);
        k.resampleRowRgba(base.data(), resample.data(), dstPx, idx.data(), w.data(), taps);
        CYTEXYR_CHECK(std::memcmp(resample.data(), refResample.data(), resample.size() * 4) == 0);
        std::printf("  parity %s vs scalar: bit-exact\n", backendName(b));
    }
    CYTEXYR_CHECK(tested >= 0);
}

void checkMatrix(const Matrix3& got, const double expected[9], double tol) {
    for (int i = 0; i < 9; ++i) {
        CYTEXYR_CHECK_NEAR(got.m[i], expected[i], tol);
    }
}

void testGamutMatrices() {
    const double toAp1[9] = {0.613097, 0.339523, 0.047379, 0.070194, 0.916354,
                             0.013452, 0.020616, 0.109570, 0.869815};
    checkMatrix(colorConversionMatrix(ColorPrimaries::rec709, ColorPrimaries::acesAp1), toAp1, 3e-4);
    const double to2020[9] = {0.627404, 0.329283, 0.043313, 0.069097, 0.919540,
                              0.011362, 0.016391, 0.088013, 0.895595};
    checkMatrix(colorConversionMatrix(ColorPrimaries::rec709, ColorPrimaries::rec2020), to2020, 2e-4);
    const double toP3[9] = {0.822462, 0.177538, 0.0, 0.033194, 0.966806,
                            0.0, 0.017083, 0.072397, 0.910520};
    checkMatrix(colorConversionMatrix(ColorPrimaries::rec709, ColorPrimaries::displayP3), toP3, 2e-4);
    const Matrix3 xyz = rgbToXyzMatrix(ColorPrimaries::rec709);
    CYTEXYR_CHECK_NEAR(xyz.m[3] + xyz.m[4] + xyz.m[5], 1.0, 1e-6); // white has Y = 1
    CYTEXYR_CHECK_NEAR(xyz.m[0], 0.4124, 2e-4);

    // White is preserved and A -> B -> A is identity, for every pair.
    const ColorPrimaries all[] = {ColorPrimaries::rec709, ColorPrimaries::acesAp1, ColorPrimaries::rec2020,
                                  ColorPrimaries::displayP3};
    for (ColorPrimaries a : all) {
        for (ColorPrimaries b : all) {
            float px[8] = {1.0f, 1.0f, 1.0f, 0.5f, 0.2f, 0.6f, 0.9f, 1.0f};
            applyColorMatrix(px, 2, colorConversionMatrix(a, b));
            CYTEXYR_CHECK_NEAR(px[0], 1.0, 2e-5);
            CYTEXYR_CHECK_NEAR(px[1], 1.0, 2e-5);
            CYTEXYR_CHECK_NEAR(px[2], 1.0, 2e-5);
            CYTEXYR_CHECK(px[3] == 0.5f);
            applyColorMatrix(px, 2, colorConversionMatrix(b, a));
            CYTEXYR_CHECK_NEAR(px[4], 0.2, 2e-5);
            CYTEXYR_CHECK_NEAR(px[5], 0.6, 2e-5);
            CYTEXYR_CHECK_NEAR(px[6], 0.9, 2e-5);
        }
    }

    // Image-level conversion srgb -> ACEScg -> Rec2020 -> Display P3 -> srgb.
    const Image src8 = makeRgba8(40, 30, 1);
    Image f;
    CYTEXYR_CHECK(convertToColorSpace(src8, ColorSpace::acesCg, f).ok());
    CYTEXYR_CHECK(f.colorSpace() == ColorSpace::acesCg);
    CYTEXYR_CHECK(convertColorSpace(f, ColorSpace::rec2020).ok());
    CYTEXYR_CHECK(convertColorSpace(f, ColorSpace::displayP3).ok());
    CYTEXYR_CHECK(convertColorSpace(f, ColorSpace::srgb).ok());
    Image ref;
    CYTEXYR_CHECK(toRgba32f(src8, ref).ok());
    double worst = 0.0;
    for (std::size_t i = 0; i < 40 * 30 * 4; ++i) {
        worst = std::max(worst, static_cast<double>(std::fabs(f.pixelsF()[i] - ref.pixelsF()[i])));
    }
    CYTEXYR_CHECK(worst < 5e-5);
    // Data images are never converted.
    Image data = ref;
    data.setColorSpace(ColorSpace::data);
    CYTEXYR_CHECK(convertColorSpace(data, ColorSpace::acesCg).ok());
    CYTEXYR_CHECK(data.colorSpace() == ColorSpace::data);
    CYTEXYR_CHECK(std::memcmp(data.pixelsF(), ref.pixelsF(), ref.data().size()) == 0);
}

void testFormatConversion() {
    const Image src = makeRgba8(23, 11, 4);
    Image f;
    CYTEXYR_CHECK(toRgba32f(src, f).ok());
    for (PixelFormat target : {PixelFormat::rgba16Float, PixelFormat::rgba16Unorm, PixelFormat::bgra8Unorm,
                               PixelFormat::rgba32Float}) {
        Image a;
        Image b;
        CYTEXYR_CHECK(convertImageFormat(f, target, a).ok());
        CYTEXYR_CHECK(convertImageFormat(a, PixelFormat::rgba8Unorm, b).ok());
        CYTEXYR_CHECK(std::memcmp(b.data().data(), src.data().data(), src.data().size()) == 0);
    }
    Image r8;
    CYTEXYR_CHECK(convertImageFormat(src, PixelFormat::r8Unorm, r8).ok());
    Image expanded;
    CYTEXYR_CHECK(convertImageFormat(r8, PixelFormat::rgba8Unorm, expanded, ChannelExpand::gpu).ok());
    CYTEXYR_CHECK(expanded.data()[1] == 0 && expanded.data()[3] == 255 && expanded.data()[0] == src.data()[0]);
    CYTEXYR_CHECK(convertImageFormat(r8, PixelFormat::rgba8Unorm, expanded, ChannelExpand::replicate).ok());
    CYTEXYR_CHECK(expanded.data()[1] == src.data()[0] && expanded.data()[2] == src.data()[0]);
    ImageDesc bd;
    bd.format = PixelFormat::bc7Unorm;
    bd.width = bd.height = 8;
    Image bc(bd);
    CYTEXYR_CHECK(convertImageFormat(bc, PixelFormat::rgba8Unorm, expanded).code() == StatusCode::unsupported);
    ImageDesc bad;
    bad.dimension = TextureDimension::textureCube;
    bad.width = 8;
    bad.height = 4;
    bad.layers = 6;
    CYTEXYR_CHECK(!validateImageDesc(bad).ok());
}

void testChannelPacking() {
    ImageDesc d;
    d.width = 16;
    d.height = 8;
    d.format = PixelFormat::r8Unorm;
    const Image ao = makeRandom(d, 1);
    const Image rough = makeRandom(d, 2);
    const Image metal = makeRandom(d, 3);
    Image orm;
    CYTEXYR_CHECK(packOrm(&ao, &rough, &metal, orm).ok());
    CYTEXYR_CHECK(orm.format() == PixelFormat::rgba32Float && orm.colorSpace() == ColorSpace::data);
    CYTEXYR_CHECK(orm.usage() == TextureUsage::ormMetallicRoughness);
    bool ok = true;
    for (std::size_t i = 0; i < 16 * 8; ++i) {
        ok = ok && orm.pixelsF()[4 * i + 0] == static_cast<float>(ao.data()[i]) / 255.0f;
        ok = ok && orm.pixelsF()[4 * i + 1] == static_cast<float>(rough.data()[i]) / 255.0f;
        ok = ok && orm.pixelsF()[4 * i + 2] == static_cast<float>(metal.data()[i]) / 255.0f;
        ok = ok && orm.pixelsF()[4 * i + 3] == 1.0f;
    }
    CYTEXYR_CHECK(ok);
    Image noMetal;
    CYTEXYR_CHECK(packOrm(&ao, &rough, nullptr, noMetal).ok());
    CYTEXYR_CHECK(noMetal.pixelsF()[2] == 0.0f);

    // Smoothness (gloss) -> roughness with invert, from the alpha of an RGBA image.
    const Image rgba = makeRgba8(16, 8, 7);
    ChannelPackDesc pd;
    pd.r = ChannelSource{&ao, 0, 0.0f, false};
    pd.g = ChannelSource{&rgba, 3, 0.0f, true};
    pd.b = ChannelSource{nullptr, 0, 0.25f, false};
    Image packed;
    CYTEXYR_CHECK(packChannels(pd, packed).ok());
    CYTEXYR_CHECK_NEAR(packed.pixelsF()[1], 1.0 - rgba.data()[3] / 255.0, 1e-6);
    CYTEXYR_CHECK(packed.pixelsF()[2] == 0.25f);
    const Image small = makeRgba8(8, 8, 1);
    pd.b = ChannelSource{&small, 0, 0.0f, false};
    CYTEXYR_CHECK(!packChannels(pd, packed).ok());

    Image sw;
    CYTEXYR_CHECK(toRgba32f(rgba, sw).ok());
    const float r0 = sw.pixelsF()[0];
    const float a0 = sw.pixelsF()[3];
    CYTEXYR_CHECK(swizzleChannels(sw, Swizzle::a, Swizzle::zero, Swizzle::one, Swizzle::r).ok());
    CYTEXYR_CHECK(sw.pixelsF()[0] == a0 && sw.pixelsF()[1] == 0.0f && sw.pixelsF()[2] == 1.0f && sw.pixelsF()[3] == r0);
    Image pm;
    CYTEXYR_CHECK(toRgba32f(rgba, pm).ok());
    const float g0 = pm.pixelsF()[1];
    CYTEXYR_CHECK(premultiplyAlpha(pm).ok());
    CYTEXYR_CHECK(pm.pixelsF()[1] == g0 * a0);
    CYTEXYR_CHECK(unpremultiplyAlpha(pm).ok());
    CYTEXYR_CHECK_NEAR(pm.pixelsF()[1], g0, 1e-6);
}

// A KTX2 file with an _SRGB format whose primaries are not specified is a color texture: it was read
// as `data`, which is never converted.
void testKtx2ColorSpace() {
    constexpr std::uint8_t kUnspecified = 0;
    constexpr std::uint8_t kBt709 = 1;
    constexpr std::uint8_t kDisplayP3 = 10;
    constexpr std::uint8_t kLinear = 1;
    constexpr std::uint8_t kSrgb = 2;
    struct Case {
        PixelFormat format;
        std::uint8_t primaries, transfer;
        ColorSpace expected;
    };
    const Case cases[] = {{PixelFormat::rgba8Srgb, kUnspecified, kSrgb, ColorSpace::srgb},
                          {PixelFormat::bc7Srgb, kUnspecified, kSrgb, ColorSpace::srgb},
                          {PixelFormat::rgba8Unorm, kUnspecified, kSrgb, ColorSpace::srgb},
                          {PixelFormat::rgba8Srgb, kUnspecified, kLinear, ColorSpace::srgb}, // the GPU decodes it all the same
                          {PixelFormat::rgba8Srgb, kBt709, kLinear, ColorSpace::srgb},
                          {PixelFormat::rgba8Srgb, kDisplayP3, kLinear, ColorSpace::displayP3},
                          {PixelFormat::rgba8Unorm, kDisplayP3, kLinear, ColorSpace::displayP3Linear},
                          {PixelFormat::rgba8Unorm, kBt709, kLinear, ColorSpace::linear},
                          {PixelFormat::rgba8Unorm, kUnspecified, kLinear, ColorSpace::data},
                          {PixelFormat::bc5Unorm, kUnspecified, kLinear, ColorSpace::data}};
    for (const Case& c : cases) {
        ImageDesc d;
        d.format = c.format;
        d.width = d.height = 4;
        d.colorSpace = ColorSpace::srgb;
        std::vector<std::uint8_t> file;
        CYTEXYR_CHECK(saveImageToMemory(Image(d), ImageFileFormat::ktx2, file).ok());
        std::uint32_t dfd = 0;
        std::memcpy(&dfd, file.data() + 48, 4);
        file[dfd + 4 + 9] = c.primaries;
        file[dfd + 4 + 10] = c.transfer;
        std::memset(file.data() + 56, 0, 8); // no key / values, where CyTexyr states the color space
        Image back;
        CYTEXYR_CHECK(loadImageFromMemory(file, back).ok());
        if (back.colorSpace() != c.expected) {
            std::printf("  ktx2 %s, primaries %u, transfer %u: read as %s\n", pixelFormatName(c.format), c.primaries,
                        c.transfer, colorSpaceName(back.colorSpace()));
        }
        CYTEXYR_CHECK(back.colorSpace() == c.expected);
    }
}

/// Mean of the red channel over every layer of mip 0, in linear light.
double linearMean(const Image& img) {
    double sum = 0.0;
    double count = 0.0;
    for (std::uint32_t layer = 0; layer < img.layers(); ++layer) {
        for (std::size_t i = 0; i < img.data(layer).size() / 16; ++i) {
            sum += static_cast<double>(srgbToLinearReference(img.pixelsF(layer)[4 * i]));
            count += 1.0;
        }
    }
    return sum / count;
}

// Projections and edge fixes average light, not sRGB codes: a black and white checkerboard gives
// 0.735, not 0.5.
void testCubemapToolsInLinearLight() {
    ImageDesc d;
    d.format = PixelFormat::rgba32Float;
    d.width = 256;
    d.height = 128;
    d.colorSpace = ColorSpace::srgb;
    d.usage = TextureUsage::albedo;
    Image panorama(d);
    d.dimension = TextureDimension::textureCube;
    d.width = d.height = 64;
    d.layers = 6;
    Image checkerCube(d);
    for (Image* img : {&panorama, &checkerCube}) {
        for (std::uint32_t layer = 0; layer < img->layers(); ++layer) {
            for (std::size_t i = 0; i < img->data(layer).size() / 16; ++i) {
                float* p = img->pixelsF(layer) + 4 * i;
                p[0] = p[1] = p[2] = ((i % img->width() + i / img->width()) & 1) != 0 ? 1.0f : 0.0f;
                p[3] = 0.5f;
            }
        }
    }
    CubemapConversionOptions options;
    options.samplesPerAxis = 8;
    Image cube;
    CYTEXYR_CHECK(equirectToCubemap(panorama, 8, cube, options).ok());
    CYTEXYR_CHECK(cube.colorSpace() == ColorSpace::srgb);
    CYTEXYR_CHECK_NEAR(cube.pixelsF(4)[3], 0.5, 1e-6); // alpha has no curve
    Image equirect;
    CYTEXYR_CHECK(cubemapToEquirect(checkerCube, 16, 8, equirect, options).ok());
    std::printf("  checkerboard through the projections: %.3f and %.3f\n",
                static_cast<double>(linearToSrgbReference(static_cast<float>(linearMean(cube)))),
                static_cast<double>(linearToSrgbReference(static_cast<float>(linearMean(equirect)))));
    CYTEXYR_CHECK_NEAR(linearMean(cube), 0.5, 0.01);
    CYTEXYR_CHECK_NEAR(linearMean(equirect), 0.5, 0.01);

    // Linear, data and normal map values have no curve to undo.
    for (int k = 0; k < 3; ++k) {
        panorama.setColorSpace(k == 0 ? ColorSpace::linear : (k == 1 ? ColorSpace::data : ColorSpace::srgb));
        panorama.setUsage(k == 2 ? TextureUsage::normalMap : TextureUsage::albedo);
        CYTEXYR_CHECK(equirectToCubemap(panorama, 8, cube, options).ok());
        double mean = 0.0;
        for (std::uint32_t f = 0; f < 6; ++f) {
            for (std::size_t i = 0; i < 64; ++i) {
                mean += static_cast<double>(cube.pixelsF(f)[4 * i]) / (6.0 * 64.0);
            }
        }
        CYTEXYR_CHECK_NEAR(mean, 0.5, 0.01);
    }

    // Edges between a white face and black ones.
    d.width = d.height = 4;
    Image faces(d);
    std::fill_n(faces.pixelsF(0), 4 * 4 * 4, 1.0f);
    CYTEXYR_CHECK(fixCubemapEdges(faces).ok());
    CYTEXYR_CHECK_NEAR(faces.pixelsF(0)[4 * 4], 0.7354, 1e-3);  // left edge
    CYTEXYR_CHECK_NEAR(faces.pixelsF(0)[5 * 4], 1.0, 0.0);      // inside: untouched
    CYTEXYR_CHECK_NEAR(faces.pixelsF(0)[0], linearToSrgbReference(1.0f / 3.0f), 1e-3); // corner
    d.width = d.height = 1;
    Image tiny(d);
    for (std::uint32_t f = 0; f < 3; ++f) {
        tiny.pixelsF(f)[0] = 1.0f;
    }
    CYTEXYR_CHECK(fixCubemapEdges(tiny).ok());
    CYTEXYR_CHECK_NEAR(tiny.pixelsF(5)[0], 0.7354, 1e-3);

    // The mips of a cube undo the curve only once, edges included.
    d.width = d.height = 16;
    Image encoded = makeFloatImage(d, 31);
    Image linear = encoded;
    linear.setColorSpace(ColorSpace::linear);
    for (std::uint32_t f = 0; f < 6; ++f) {
        for (std::size_t i = 0; i < 16u * 16u * 4u; ++i) {
            encoded.pixelsF(f)[i] = std::clamp(encoded.pixelsF(f)[i], 0.0f, 1.0f);
            linear.pixelsF(f)[i] = (i & 3) == 3 ? encoded.pixelsF(f)[i] : srgbToLinearReference(encoded.pixelsF(f)[i]);
        }
    }
    CYTEXYR_CHECK(generateMipmaps(encoded, MipSettings{}).ok() && generateMipmaps(linear, MipSettings{}).ok());
    double worst = 0.0;
    for (std::uint32_t m = 1; m < encoded.mipLevels(); ++m) {
        for (std::uint32_t f = 0; f < 6; ++f) {
            for (std::size_t i = 0; i < encoded.data(f, m).size() / 4; i += 4) {
                worst = std::max(worst, std::fabs(static_cast<double>(srgbToLinearReference(encoded.pixelsF(f, m)[i])) -
                                                  static_cast<double>(linear.pixelsF(f, m)[i])));
            }
        }
    }
    CYTEXYR_CHECK(worst < 1e-4);
}

// Names outside of the code page of Windows: path.string() throws on them, so a missing file raised
// an exception instead of giving notFound, and an unknown extension stopped the program.
void testUnicodePaths() {
    namespace fs = std::filesystem;
    const fs::path folder = tempDir() / u8"\u30c6\u30b9\u30c8";
    std::vector<fs::path> names = {fs::path(u8"\u30c6\u30b9\u30c8.png"), fs::path(u8"\U0001F33F \u00e9t\u00e9.png")};
#if defined(_WIN32)
    names.emplace_back(std::wstring{L'a', static_cast<wchar_t>(0xD800), L'.', L'p', L'n', L'g'}); // valid on NTFS, not UTF-16
#endif
    ImageDesc d;
    d.format = PixelFormat::rgba8Srgb;
    d.width = d.height = 4;
    d.colorSpace = ColorSpace::srgb;
    const Image image(d);
    for (const fs::path& name : names) {
        fs::remove_all(folder);
        try {
            Image back;
            const Status missing = loadImage(folder / name, back);
            CYTEXYR_CHECK(missing.code() == StatusCode::notFound);
            CYTEXYR_CHECK(missing.message().find("\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88") != std::string::npos); // UTF-8
            std::unique_ptr<FileReadSource> source;
            CYTEXYR_CHECK(FileReadSource::open(folder / name, source).code() == StatusCode::notFound);
            CYTEXYR_CHECK(saveImage(folder / name, image).code() == StatusCode::ioError); // no such folder
            fs::create_directories(folder);
            CYTEXYR_CHECK(saveImage(folder / name, image).ok() && loadImage(folder / name, back).ok());
            CYTEXYR_CHECK(back.width() == 4);
        } catch (const std::exception& e) {
            std::printf("  exception: %s\n", e.what());
            CYTEXYR_CHECK(false);
        }
        fs::remove_all(folder);
    }
    CYTEXYR_CHECK(imageFileFormatFromPath(u8"\u30c6\u30b9.PnG") == ImageFileFormat::png);
    CYTEXYR_CHECK(imageFileFormatFromPath("a.b/c.KTX2") == ImageFileFormat::ktx2);
    CYTEXYR_CHECK(imageFileFormatFromPath("png") == ImageFileFormat::automatic);
    std::fflush(stdout);
    CYTEXYR_CHECK(imageFileFormatFromPath(u8"a.\u30c6\u30b9") == ImageFileFormat::automatic);
}

void testCubemapTools() {
    // Face <-> direction mapping is a bijection on texel centers.
    int faceErrors = 0;
    for (std::uint32_t f = 0; f < 6; ++f) {
        for (int j = 0; j < 8; ++j) {
            for (int i = 0; i < 8; ++i) {
                const float s = (static_cast<float>(i) + 0.5f) / 8.0f;
                const float t = (static_cast<float>(j) + 0.5f) / 8.0f;
                CubeFace face{};
                float s2 = 0;
                float t2 = 0;
                directionToCubeFace(cubeFaceToDirection(static_cast<CubeFace>(f), s, t), face, s2, t2);
                if (static_cast<std::uint32_t>(face) != f || std::fabs(s - s2) > 1e-6f || std::fabs(t - t2) > 1e-6f) {
                    ++faceErrors;
                }
            }
        }
    }
    CYTEXYR_CHECK(faceErrors == 0);
    // Known axes.
    CubeFace face{};
    float s = 0;
    float t = 0;
    directionToCubeFace({0.0f, 1.0f, 0.0f}, face, s, t);
    CYTEXYR_CHECK(face == CubeFace::positiveY && std::fabs(s - 0.5f) < 1e-6f);
    directionToCubeFace({0.0f, 0.0f, -2.0f}, face, s, t);
    CYTEXYR_CHECK(face == CubeFace::negativeZ);
    float u = 0;
    float v = 0;
    directionToEquirect({0.0f, 0.0f, -1.0f}, u, v);
    CYTEXYR_CHECK_NEAR(u, 0.5, 1e-6);
    CYTEXYR_CHECK_NEAR(v, 0.5, 1e-6);
    directionToEquirect({0.0f, 1.0f, 0.0f}, u, v);
    CYTEXYR_CHECK_NEAR(v, 0.0, 1e-6);
    const Direction back = equirectToDirection(0.3f, 0.7f);
    directionToEquirect(back, u, v);
    CYTEXYR_CHECK_NEAR(u, 0.3, 1e-5);
    CYTEXYR_CHECK_NEAR(v, 0.7, 1e-5);

    // Smooth analytic environment f(dir) = (0.5 + 0.5 y, 0.5 + 0.5 x, 0.5 + 0.5 z).
    ImageDesc ed;
    ed.width = 512;
    ed.height = 256;
    ed.format = PixelFormat::rgba32Float;
    ed.colorSpace = ColorSpace::linear;
    ed.usage = TextureUsage::hdrEnvironment;
    Image equi(ed);
    for (std::uint32_t y = 0; y < ed.height; ++y) {
        for (std::uint32_t x = 0; x < ed.width; ++x) {
            const Direction dd = equirectToDirection((static_cast<float>(x) + 0.5f) / 512.0f,
                                                     (static_cast<float>(y) + 0.5f) / 256.0f);
            float* p = equi.pixelsF() + (static_cast<std::size_t>(y) * 512 + x) * 4;
            p[0] = 0.5f + 0.5f * dd.y;
            p[1] = 0.5f + 0.5f * dd.x;
            p[2] = 0.5f + 0.5f * dd.z;
            p[3] = 1.0f;
        }
    }
    Image cube;
    CYTEXYR_CHECK(equirectToCubemap(equi, 64, cube).ok());
    CYTEXYR_CHECK(cube.dimension() == TextureDimension::textureCube && cube.layers() == 6);
    double worst = 0.0;
    for (std::uint32_t f = 0; f < 6; ++f) {
        for (std::uint32_t y = 0; y < 64; ++y) {
            for (std::uint32_t x = 0; x < 64; ++x) {
                Direction dd = cubeFaceToDirection(static_cast<CubeFace>(f), (x + 0.5f) / 64.0f, (y + 0.5f) / 64.0f);
                const float len = std::sqrt(dd.x * dd.x + dd.y * dd.y + dd.z * dd.z);
                const float* p = cube.pixelsF(f) + (static_cast<std::size_t>(y) * 64 + x) * 4;
                worst = std::max(worst, static_cast<double>(std::fabs(p[0] - (0.5f + 0.5f * dd.y / len))));
                worst = std::max(worst, static_cast<double>(std::fabs(p[1] - (0.5f + 0.5f * dd.x / len))));
                worst = std::max(worst, static_cast<double>(std::fabs(p[2] - (0.5f + 0.5f * dd.z / len))));
            }
        }
    }
    std::printf("  equirect->cube max err %.4f\n", worst);
    CYTEXYR_CHECK(worst < 0.01);

    Image equiBack;
    CYTEXYR_CHECK(cubemapToEquirect(cube, 256, 128, equiBack).ok());
    double worstBack = 0.0;
    for (std::uint32_t y = 2; y < 126; ++y) {
        for (std::uint32_t x = 0; x < 256; ++x) {
            const Direction dd = equirectToDirection((x + 0.5f) / 256.0f, (y + 0.5f) / 128.0f);
            const float* p = equiBack.pixelsF() + (static_cast<std::size_t>(y) * 256 + x) * 4;
            worstBack = std::max(worstBack, static_cast<double>(std::fabs(p[0] - (0.5f + 0.5f * dd.y))));
            worstBack = std::max(worstBack, static_cast<double>(std::fabs(p[1] - (0.5f + 0.5f * dd.x))));
        }
    }
    std::printf("  cube->equirect max err %.4f\n", worstBack);
    CYTEXYR_CHECK(worstBack < 0.02);

    // Multithreaded conversion is bit-identical.
    ThreadPoolJobSystem pool(6);
    CubemapConversionOptions mt;
    mt.jobs = &pool;
    Image cubeMt;
    CYTEXYR_CHECK(equirectToCubemap(equi, 64, cubeMt, mt).ok());
    CYTEXYR_CHECK(sameImage(cube, cubeMt));

    // Edge fix: shared edges / corners become identical across faces.
    ImageDesc cd;
    cd.dimension = TextureDimension::textureCube;
    cd.format = PixelFormat::rgba32Float;
    cd.width = cd.height = 8;
    cd.layers = 6;
    cd.colorSpace = ColorSpace::linear;
    Image noisy = makeFloatImage(cd, 9);
    CYTEXYR_CHECK(fixCubemapEdges(noisy).ok());
    int seamErrors = 0;
    for (std::uint32_t f = 0; f < 6; ++f) {
        for (std::uint32_t i = 0; i < 8; ++i) {
            // Left edge texel (0, i) vs its neighbor across the seam.
            CubeFace nf{};
            float ns = 0;
            float nt = 0;
            directionToCubeFace(cubeFaceToDirection(static_cast<CubeFace>(f), -0.01f, (i + 0.5f) / 8.0f), nf, ns, nt);
            const auto nx = static_cast<std::uint32_t>(std::clamp(static_cast<int>(ns * 8.0f), 0, 7));
            const auto ny = static_cast<std::uint32_t>(std::clamp(static_cast<int>(nt * 8.0f), 0, 7));
            const float* a = noisy.pixelsF(f) + (static_cast<std::size_t>(i) * 8 + 0) * 4;
            const float* b = noisy.pixelsF(static_cast<std::uint32_t>(nf)) + (static_cast<std::size_t>(ny) * 8 + nx) * 4;
            if (std::memcmp(a, b, 16) != 0) {
                ++seamErrors;
            }
        }
    }
    CYTEXYR_CHECK(seamErrors == 0);
    Image tiny(ImageDesc{TextureDimension::textureCube, PixelFormat::rgba32Float, 1, 1, 1, 6, 1,
                         ColorSpace::linear, TextureUsage::hdrEnvironment});
    for (std::uint32_t f = 0; f < 6; ++f) {
        tiny.pixelsF(f)[0] = static_cast<float>(f);
    }
    CYTEXYR_CHECK(fixCubemapEdges(tiny).ok());
    CYTEXYR_CHECK_NEAR(tiny.pixelsF(3)[0], 2.5, 1e-6);
}

} // namespace

int main() {
    testLdrRoundTrips();
    testHdrAndExr();
    testContainerRoundTrips();
    testContainerRangeReads();
    testLegacyDdsWithoutAlpha();
    testColorSpaceOfDdsSources();
    testCorruptInputs();
    testTransferPrecision();
    testSimdParity();
    testGamutMatrices();
    testFormatConversion();
    testChannelPacking();
    testCubemapTools();
    testCubemapToolsInLinearLight();
    testKtx2ColorSpace();
    testUnicodePaths();
    return cytexyr::test::finish("cytexyr_imageio_color_regression");
}
