// Cooks a PBR texture set for PC: albedo -> BC7 sRGB, normal -> BC5, ORM (AO/Roughness/Metallic
// packed from three masks, with Toksvig roughness anti-aliasing driven by the normal map) -> BC7.
// Inputs are synthesized so the example is self-contained; outputs are written as .cytex.

#include "cytexyr/CyTexyr.h"

#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace cytexyr;

namespace {

Image synth(std::uint32_t n, TextureUsage usage, ColorSpace cs, int kind) {
    ImageDesc d;
    d.width = d.height = n;
    d.format = PixelFormat::rgba32Float;
    d.colorSpace = cs;
    d.usage = usage;
    Image img(d);
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            float* p = img.pixelsF() + (static_cast<std::size_t>(y) * n + x) * 4;
            const float u = static_cast<float>(x) / static_cast<float>(n);
            const float v = static_cast<float>(y) / static_cast<float>(n);
            const float bump = std::sin(u * 120.0f) * std::sin(v * 120.0f);
            switch (kind) {
            case 0: // albedo
                p[0] = 0.55f + 0.2f * bump;
                p[1] = 0.35f + 0.1f * v;
                p[2] = 0.25f;
                break;
            case 1: { // high-frequency normal map (unorm)
                const float nx = 0.5f * std::cos(u * 120.0f) * std::sin(v * 120.0f);
                const float ny = 0.5f * std::sin(u * 120.0f) * std::cos(v * 120.0f);
                const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
                p[0] = nx * 0.5f + 0.5f;
                p[1] = ny * 0.5f + 0.5f;
                p[2] = nz * 0.5f + 0.5f;
                break;
            }
            case 2: // AO
                p[0] = p[1] = p[2] = 0.7f + 0.3f * bump;
                break;
            case 3: // roughness
                p[0] = p[1] = p[2] = 0.25f;
                break;
            default: // metallic
                p[0] = p[1] = p[2] = u > 0.5f ? 1.0f : 0.0f;
                break;
            }
            p[3] = 1.0f;
        }
    }
    return img;
}

bool cookAndWrite(const Image& src, const TexCookSettings& s, const std::filesystem::path& out) {
    std::vector<std::uint8_t> bytes;
    CookedTexture cooked;
    Status st = cookTexture(src, s, cooked);
    if (st.ok()) {
        st = writeCookedCytex(cooked, s, bytes);
    }
    if (st.ok()) {
        st = writeFileBytes(out, bytes);
    }
    if (!st.ok()) {
        std::fprintf(stderr, "%s: %s\n", out.string().c_str(), st.message().c_str());
        return false;
    }
    std::printf("%-28s %s, %u mips, %zu bytes\n", out.filename().string().c_str(), pixelFormatName(cooked.image.format()),
                cooked.image.mipLevels(), bytes.size());
    return true;
}

} // namespace

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cytexyr_examples";
    std::filesystem::create_directories(dir);
    ThreadPoolJobSystem jobs;
    TexCookSettings s;
    s.jobs = &jobs;
    s.quality = EncodeQuality::normal;

    const Image albedo = synth(512, TextureUsage::albedo, ColorSpace::srgb, 0);
    const Image normal = synth(512, TextureUsage::normalMap, ColorSpace::data, 1);
    const Image ao = synth(512, TextureUsage::mask, ColorSpace::data, 2);
    const Image rough = synth(512, TextureUsage::roughness, ColorSpace::data, 3);
    const Image metal = synth(512, TextureUsage::mask, ColorSpace::data, 4);
    Image orm;
    if (!packOrm(&ao, &rough, &metal, orm).ok()) {
        return 1;
    }
    bool ok = cookAndWrite(albedo, s, dir / "rock_albedo.cytex");
    ok = ok && cookAndWrite(normal, s, dir / "rock_normal.cytex");
    TexCookSettings ormSettings = s;
    ormSettings.mips.toksvigNormalMap = &normal; // roughness grows where normals disperse
    ormSettings.mips.roughnessChannel = 1;
    ok = ok && cookAndWrite(orm, ormSettings, dir / "rock_orm.cytex");
    return ok ? 0 : 1;
}
