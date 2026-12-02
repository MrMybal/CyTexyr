# CyTexyr — Plan d'Architecture & Spécification Complète

> **Document de référence & brief d'implémentation** destiné à guider le développement complet de **CyTexyr** (Librairie de Lecture/Écriture d'Images, Colorimétrie, Mipmaps Pro, Cooking Textures GPU BCn/ASTC & Sparse Virtual Texturing de **Cyngine** — l'exact jumeau de **`Cyprisme`** pour les textures), **100 % standalone** et alignée sur les standards de **`CyDSP`** et **`Cyprisme`**.

---

## 1. Vision & Positionnement dans l'écosystème Cyngine

**CyTexyr** est une librairie **C++20 standalone (licence MIT, zéro dépendance GPU / Vulkan)** dédiée à tout le cycle de vie des images et textures 2D, Cubemaps, Arrays et 3D :

* **Zéro dépendance GPU / moteur** : aucun header Vulkan, DX12, Metal, OpenGL ou Unreal. Réutilisable immédiatement dans **`Cyveyl`**, **`CyPakyr`**, **`Shaderixel`**, **`CyImgView`**, **`Cy3DView`** et **`CyGameSDK`**.
* **Ce que `CyTexyr` couvre de bout en bout** :
  1. **Lecture & Écriture multi-formats** : PNG, JPG, TGA, BMP, Radiance `.hdr`, OpenEXR `.exr` *(float16/32 HDR)*, DDS, KTX2, et format natif **`.cytex`**.
  2. **Colorimétrie & Traitement Pro (SIMD)** : espaces **sRGB, Linear, ACEScg, Rec.709, Rec.2020, Display-P3**, channel packing/swizzling *(ex. ORM = AO/Roughness/Metallic)*, conversion **Equirectangular HDRI ↔ Cubemap**, génération de **Mipmaps** haute qualité *(Box, Triangle, Kaiser, Lanczos3, renormalisation Normal Maps, **anti-aliasing Roughness Toksvig**, préservation de couverture Alpha-Test, edge-fix Cubemaps)*.
  3. **Encodage GPU Bloc-Compressé (multi-threadé + SIMD)** : **BC1, BC4, BC5 (normales), BC6H (HDR), BC7 (PBR haute qualité)** pour PC, et **ASTC** *(4×4, 6×6, 8×8)* pour Android/macOS — avec métadonnées de blocs alignées prêtes pour **`CyFold::Texture`** *(décompression directe sur GPU)*.
  4. **Format Streaming `.cytex` + KTX2 + Sparse Virtual Texturing (SVT)** :
     * **Mip-Tail résident** *(petits mips toujours en mémoire → jamais de texture manquante)* + **Mip-Streaming par plage d'octets** *(compatible `CyPakyr::ReadRange`)* pour charger le 4K/8K Mip-0 uniquement à la demande.
     * **Tuiles SVT (128×128 / 256×256 + bordure anisotrope)** + **`SvtPageTable`** + headers partagés C++20 ↔ Slang (`shaders/cytexyr/CyTexyrShared.slang`) consommés directement par **`Cyveyl`**.

---

## 2. Standards d'ingénierie (alignés sur `CyDSP` & `Cyprisme`)

* **Langage & Build** : CMake **3.24+**, **C++20**, bibliothèques statiques portables exportées via `find_package(CyTexyr CONFIG REQUIRED)`.
* **Plateformes cibles** : Windows x64, Linux x64, macOS (ARM64/x64), Android ARM64.
* **Portabilité SIMD** :
  * **Interdiction** de `-march=native` global et de `-ffast-math` / `/fp:fast`.
  * **Dispatch runtime** (`automatic`, `scalar`, `sse2`, `avx2`, `avx512`, `neon`, `sve`) dans `src/simd/`, avec parité vérifiée SIMD vs Scalar.
* **Déterminisme du cooking** : même image source + `TexCookSettings` → fichier `.cytex` / KTX2 **identique au bit près** (indépendant du nombre de threads).
* **Dépendances tierces minimales & vendored *(zéro téléchargement au configure CMake)*** :
  * Uniquement dans les cibles `ImageIo` / `Cook`, toutes épinglées dans `third_party/` avec `third_party/manifest.json`, `third_party/licenses/` et `docs/Licensing.md` :
    * `stb` (`stb_image.h`, `stb_image_write.h` — MIT / Public Domain) pour PNG/JPG/TGA/BMP/HDR.
    * `tinyexr` (BSD-3-Clause) + `miniz` (MIT) pour OpenEXR `.exr` HDR.
    * `bc7enc_rdo` (MIT / Public Domain) *(ou encodeur BCn C++20 intégré)* pour BC1/BC4/BC5/BC7 rapide haute qualité (et `astc-encoder` Apache-2.0 optionnel pour ASTC).
  * **`CyTexyr::Runtime`** reste **100 % zéro dépendance tierce** !
* **Validation opt-in** : `CYTEXYR_BUILD_TESTS`, `CYTEXYR_BUILD_CLI`, `CYTEXYR_BUILD_MEASUREMENTS`, `CYTEXYR_SANITIZE_ADDRESS` (OFF par défaut).
* **Licence** : MIT, Copyright © 2026 MrMybal CyberAlien.

---

## 3. Architecture des Cibles CMake & Arborescence

### 3.1 Cibles exportées
| Cible CMake | Rôle | Dépendances |
| --- | --- | --- |
| `CyTexyr::Runtime` | Lecture `.cytex` & KTX2/DDS (header, mip-tail, lecture par plage mip/tuile SVT), `SvtPageTable`, `MipStreamer`, descripteurs agnostiques GPU, structs partagées C++20 ↔ Slang. Ultra-léger pour le jeu final. | Aucune (STL C++20) |
| `CyTexyr::ImageIo` | Lecture/écriture d'images brutes `Image` (PNG, JPG, TGA, BMP, HDR, EXR, DDS, KTX2). | `CyTexyr::Runtime`, `stb`, `tinyexr`, `miniz` (vendored) |
| `CyTexyr::Cook` | Colorimétrie SIMD, Channel Packing, HDRI ↔ Cubemap, Mipmaps (Kaiser/Lanczos/Normal/Toksvig/AlphaCoverage), encodage GPU **BC1/BC4/BC5/BC6H/BC7** (+ ASTC opt-in), baking **SVT Tiles**, écriture `.cytex` & KTX2. | `CyTexyr::ImageIo`, encodeurs BCn/ASTC |
| `CyTexyr::CyTexyr` | Cible complète regroupant `Runtime` + `ImageIo` + `Cook`. | — |
| `cytexyr_cli` *(opt-in)* | Outil CLI : `cook`, `inspect`, `pack-orm`, `hdri-to-cubemap`, `export-png`, `psnr`. | `CyTexyr::CyTexyr` |

### 3.2 Arborescence du dépôt
```text
CyTexyr/
├── CMakeLists.txt
├── CMakePresets.json
├── LICENSE
├── README.md
├── README.fr.md
├── VERSION.md
├── .clang-format
├── .gitignore
├── cmake/
│   ├── CyTexyrConfig.cmake.in
│   ├── SimdTargets.cmake
│   └── toolchains/
├── docs/
│   ├── Architecture.md
│   ├── BinaryFormat.md                # Format .cytex (Mip-Tail, Mip-Streaming, Tuiles SVT) & KTX2
│   ├── ColorAndMipmaps.md             # sRGB/ACEScg/Rec2020, Kaiser, Normal maps, Toksvig, Alpha-Test
│   ├── BlockCompression.md            # BC1/BC4/BC5/BC6H/BC7 & ASTC + lien futur CyFold::Texture
│   ├── VirtualTexturingSvt.md         # SVT PageTable, feedback GPU et branchement Cyveyl
│   ├── Licensing.md
│   ├── ConsumerHandoff.md             # Contrat prêt pour Cyveyl, CyPakyr, Shaderixel, CyImgView
│   └── Validation.md
├── include/
│   └── cytexyr/
│       ├── CyTexyr.h                  # Umbrella header
│       ├── core/
│       │   ├── Cpu.h                  # Détection & dispatch SIMD runtime
│       │   ├── Hash.h                 # XXH64 déterministe
│       │   ├── JobSystem.h            # IJobSystem injectable + pool par défaut
│       │   ├── PixelFormat.h          # Formats non-compressés (R8..RGBA32F) & blocs (BC1..BC7, ASTC)
│       │   ├── Status.h
│       │   ├── Types.h                # ColorSpace, TextureDimension (2D/Cube/Array/3D), TextureUsage
│       │   └── Version.h
│       ├── shared/
│       │   ├── GpuCommon.h            # Macros compatibilité C++20 <-> Slang
│       │   └── GpuSvtDesc.h           # Descripteurs SVT PageTable, TileCoord, FeedbackEntry (align 16B)
│       ├── runtime/
│       │   ├── TextureAsset.h         # Métadonnées, offsets/tailles de chaque Mip & Tuile SVT
│       │   ├── CytexReader.h          # Lecture complète ou partielle (Header + MipTail, ou 1 Mip / 1 Tuile)
│       │   ├── Ktx2DdsReader.h        # Lecture directe KTX2 & DDS sans dépendance externe
│       │   ├── MipStreamer.h          # Planificateur de résidency Mips sous budget VRAM
│       │   └── SvtPageTable.h         # Gestionnaire de pages Sparse Virtual Texturing (CPU + feedback GPU)
│       ├── imageio/
│       │   ├── Image.h                # Conteneur image générique (2D/Cube/Array/3D, mip chain, float/u8)
│       │   └── ImageCodec.h           # loadImage() / saveImage() (PNG, JPG, TGA, BMP, HDR, EXR, DDS, KTX2)
│       ├── process/
│       │   ├── ColorSpace.h           # Conversions SIMD sRGB <-> Linear <-> ACEScg <-> Rec2020 <-> P3
│       │   ├── ChannelPacker.h        # Swizzle & packing (ex. ORM, Normal+Roughness), premultiply alpha
│       │   ├── CubemapTools.h         # Equirectangular HDRI <-> Cubemap, edge-fix
│       │   └── MipGenerator.h         # Box/Triangle/Kaiser/Lanczos, Normal renorm, Toksvig, AlphaCoverage
│       └── cook/
│           ├── BlockEncoder.h         # Encodage multi-threadé BC1, BC4, BC5, BC6H, BC7 (+ ASTC opt-in)
│           ├── SvtBaker.h             # Découpage en tuiles SVT 128x128/256x256 + bordures anisotropes
│           ├── TextureCooker.h        # Pipeline complet Image -> Mips -> Encode -> .cytex / KTX2
│           └── CytexWriter.h          # Sérialisation déterministe .cytex (et KTX2) + interface ITileCompressor
├── shaders/
│   └── cytexyr/
│       └── CyTexyrShared.slang        # Importe include/cytexyr/shared/* (pour SVT dans Cyveyl)
├── src/
│   ├── core/
│   ├── runtime/
│   ├── imageio/
│   ├── process/
│   ├── cook/
│   └── simd/                          # Scalar.cpp, Avx2.cpp, Avx512.cpp, Neon.cpp
├── cli/
│   └── main.cpp
├── examples/
│   ├── LoadAndInspectImage.cpp
│   ├── CookPbrTextureSetOrmBc7.cpp
│   ├── HdriToCubemapBc6h.cpp
│   └── SvtStreamingSimulation.cpp
├── tests/
│   ├── Contracts.cpp                  # PixelFormat tailles blocs, align 16B C++<->Slang, .cytex header
│   ├── ImageIoAndColorRegression.cpp  # Round-trip PNG/TGA/HDR/EXR/DDS/KTX2, précision sRGB/ACEScg/SIMD
│   ├── MipmapAndToksvigRegression.cpp # Kaiser vs Box, Normal renorm, Toksvig roughness, AlphaCoverage
│   ├── BlockEncodeQualityRegression.cpp # PSNR/RMSE BC1/BC4/BC5/BC6H/BC7 (+ ASTC) + déterminisme bit-à-bit
│   ├── StreamingAndSvtRegression.cpp  # Lecture MipTail seul, ReadRange 1 mip, Tuiles SVT + bordures
│   └── Measurements.cpp               # Vitesse encodage BC7/BC5/BC6H (MPix/s) & mipmaps SIMD
├── scripts/
│   ├── build.py
│   ├── validate.py
│   ├── verify_simd.py
│   └── build_android.py
└── third_party/
    ├── manifest.json
    ├── licenses/
    ├── stb/
    ├── tinyexr/
    ├── miniz/
    └── bc7enc_rdo/
```

---

## 4. Spécifications Techniques Clés

### 4.1 Formats & Colorimétrie Stricte (prêt pour `OpenPBR` + `AgX` dans `Cyveyl`)
* Chaque `Image` et `TextureAsset` transporte explicitement son `ColorSpace` (`Linear`, `Srgb`, `AcesCg`, `Rec2020`, `DisplayP3`) et son `TextureUsage` (`Albedo`, `NormalMap`, `OrmMetallicRoughness`, `HdrEnvironment`, `Mask`, `Ui`, `Lut3D`).
* **Règle d'or** : tous les filtrages (mipmaps, redimensionnement, conversion HDRI→Cubemap) sont effectués en **espace linéaire `float32`** avant ré-encodage final → zéro assombrissement des mipmaps !
* **Normal Map + Toksvig Roughness Anti-Aliasing** : lorsque le cooker reçoit une paire `(NormalMap, RoughnessMap)`, il calcule la dispersion des normales lors du downsampling des mips et augmente physiquement la rugosité des mips lointains → supprime le scintillement spéculaire dans **`Cyveyl`**.
* **Alpha-Test Coverage Preservation** : recalcule le seuil/scaling alpha sur chaque niveau de mip afin que le pourcentage de pixels couverts reste constant à distance (feuillages, grilles, grillages).

### 4.2 Encodage GPU Multiplateforme (`BC1/4/5/6H/7` & `ASTC`)
* **Profil PC (`x64`)** :
  * `BC1` (RGB / alpha 1 bit), `BC4` (1 canal ex. Height/AO), `BC5` (2 canaux XY haute précision pour Normal Maps — Z reconstruit dans le shader), `BC6H` (HDR float16 pour Skyboxes / IBL / EXR), `BC7` (RGBA haute qualité pour Albedo/PBR).
* **Profil Mobile / Apple (`Android / macOS`)** :
  * **ASTC** (`4x4`, `6x6`, `8x8` LDR & HDR) via backend optionnel propre (`CYTEXYR_ENABLE_ASTC`).
* **Sélection automatique par `TextureUsage` + `TargetPlatform`** (ex. `NormalMap + PC` → `BC5`, `HdrEnvironment + PC` → `BC6H`, `Albedo + PC` → `BC7`, `Albedo + Android` → `ASTC_4x4`).
* **Compatibilité future `CyFold::Texture`** : l'interface `ITileCompressor` de `.cytex` permet de stocker chaque niveau de Mip ou tuile SVT en brut (`StoredRaw`) aujourd'hui, et d'y brancher **`CyFold::Texture`** demain pour la décompression directe sur GPU dans `Cyveyl` !

### 4.3 Format `.cytex`, Mip-Streaming & Sparse Virtual Texturing (SVT)
* **En-tête 64 octets (little-endian)** :
  * `magic[8] = {'C','Y','T','E','X','Y','R','\x01'}`
  * `width`, `height`, `depth`, `arrayLayers`, `mipCount`, `pixelFormat`, `colorSpace`, `dimension`, `svtTileSize` *(0 si texture classique, 128/256 si SVT)*, `mipTailFirstLevel`, `contentHashXxh64`.
* **Layout physique optimisé streaming** :
  1. `Header` + `MipDirectory` / `SvtTileDirectory`
  2. **`MipTail` contigu** *(tous les mips ≤ 64×64)* → chargé en une seule lecture au démarrage de l'asset !
  3. **Mips haute résolution** *(128 → 4096/8192)* ou **Tuiles SVT** alignés sur **4 KB** → lus individuellement à la demande via `CyPakyr::ReadRange` !
* **SVT (`SvtPageTable` + `CyTexyrShared.slang`)** :
  * Découpe les textures 4K/8K/16K en tuiles `128×128` ou `256×256` avec bordure de 4–8 pixels (filtrage anisotrope sans coutures), gère le décodage des buffers de feedback GPU de `Cyveyl` et l'allocation/éviction LRU dans le cache physique de tuiles VRAM.

---

## 5. Feuille de Route par Jalons (Exécution Séquentielle)

### Jalon 0 — Socle Projet, `PixelFormat`, SIMD Runtime & Structs C++ ↔ Slang
* [ ] Initialiser le dépôt (`LICENSE` MIT © 2026 MrMybal CyberAlien, `CMakeLists.txt`, `CMakePresets.json`, export `CyTexyrConfig.cmake`, `SimdTargets.cmake`).
* [ ] Vendoring propre de `stb`, `tinyexr`, `miniz` (et `bc7enc_rdo` MIT) dans `third_party/` + `manifest.json` + `third_party/licenses/` + `docs/Licensing.md`.
* [ ] Implémenter `core/` (`Cpu.h`, `Hash.h` XXH64, `JobSystem.h`, `PixelFormat.h`, `Types.h`) et `shared/` (`GpuCommon.h`, `GpuSvtDesc.h` + `shaders/cytexyr/CyTexyrShared.slang`).
* **Validation** : `Contracts.cpp` (calcul exact des tailles de blocs BC1–BC7/ASTC, alignement 16B C++ ↔ Slang).

### Jalon 1 — Lecture / Écriture d'Images (`CyTexyr::ImageIo`) & Colorimétrie SIMD
* [ ] Implémenter `imageio/Image.h`, `imageio/ImageCodec.h` (PNG, JPG, TGA, BMP, HDR, EXR, DDS, KTX2), `runtime/Ktx2DdsReader.h`.
* [ ] Implémenter `process/ColorSpace.h` (sRGB/Linear/ACEScg/Rec2020/P3) + kernels `src/simd/` (`Scalar/Avx2/Avx512/Neon`), `process/ChannelPacker.h` (ORM packing) et `process/CubemapTools.h` (HDRI Equirectangular ↔ Cubemap).
* **Validation** : `ImageIoAndColorRegression.cpp` (round-trip PNG/TGA/HDR/EXR/DDS/KTX2, parité SIMD vs Scalar, précision conversions colorimétriques).

### Jalon 2 — Mipmaps Pro (Kaiser, Normal, Toksvig, Alpha-Test, Cubemap Edge-Fix)
* [ ] Implémenter `process/MipGenerator.h` (Box, Triangle, Kaiser, Lanczos3 en linéaire strict SIMD, renormalisation Normal Map, **Toksvig Roughness Anti-Aliasing**, **Alpha Coverage Preservation**, Cubemap edge-fix).
* **Validation** : `MipmapAndToksvigRegression.cpp` (conservation de luminance moyenne en linéaire, norme unitaire des normal maps sur tous les mips, couverture alpha préservée à `< 2 %` d'écart, augmentation attendue de la rugosité Toksvig sur normale haute fréquence).

### Jalon 3 — Encodage Bloc GPU (`BC1/BC4/BC5/BC6H/BC7` + ASTC opt-in) & Format `.cytex`
* [ ] Implémenter `cook/BlockEncoder.h` (multi-threadé déterministe via `IJobSystem` : BC1, BC4, BC5, BC6H HDR, BC7 + ASTC opt-in), `cook/TextureCooker.h`, `cook/CytexWriter.h` (`.cytex` + KTX2 + `ITileCompressor`), `runtime/CytexReader.h` et `cli/main.cpp`.
* **Validation** : `BlockEncodeQualityRegression.cpp` (PSNR vérifié sur images synthétiques Albedo/Normal/HDR pour BC1/4/5/6H/7, round-trip `.cytex` & KTX2, **déterminisme bit-à-bit 1 thread == N threads**).

### Jalon 4 — Mip-Streaming & Sparse Virtual Texturing (SVT)
* [ ] Implémenter `cook/SvtBaker.h` (tuiles 128×128 / 256×256 avec bordures anisotropes), `runtime/MipStreamer.h` et `runtime/SvtPageTable.h` (résidency VRAM, décodage feedback GPU, éviction LRU, MipTail toujours résident).
* **Validation** : `StreamingAndSvtRegression.cpp` (chargement `MipTail` seul sans lire Mip-0, lecture par plage exacte d'un seul mip / d'une seule tuile SVT, intégrité des bordures de tuiles SVT).

### Jalon 5 — Benchmarks, Multiplateforme & Handoff **`Cyveyl` / `CyPakyr`**
* [ ] Implémenter `tests/Measurements.cpp` (débit encodage BC7/BC5/BC6H en MPix/s, génération mipmaps Kaiser SIMD, temps lecture MipTail `.cytex`).
* [ ] Finaliser `scripts/build.py`, `scripts/validate.py`, `scripts/verify_simd.py`, `scripts/build_android.py`, les 4 exemples dans `examples/` et `docs/ConsumerHandoff.md` (incluant export `CyTexyr_SHADERS_DIR` pour **`Cyveyl`**).

---

## 6. Consignes Opérationnelles pour l'Agent d'Implémentation

1. **Zéro dépendance GPU / Vulkan** : `CyTexyr` manipule uniquement des données CPU et des formats de blocs GPU prêts pour upload.
2. **Séparation stricte `Runtime` vs `Cook`** : `CyTexyr::Runtime` ne doit **jamais** dépendre de `stb`, `tinyexr` ni des encodeurs BC7/ASTC (le jeu final lit uniquement des `.cytex` / KTX2 cuits).
3. **Zéro téléchargement au configure CMake** : toutes les libs tierces (`stb`, `tinyexr`, `miniz`, `bc7enc_rdo`) sont vendored proprement dans `third_party/` avec leurs licences.
4. **Avancer jalon par jalon** : compiler sans warnings critiques (`/W4` / `-Wall -Wextra`) et passer 100 % des tests du jalon `N` avant d'ouvrir le jalon `N+1`.
