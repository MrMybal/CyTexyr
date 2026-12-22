---
id: api
title: Référence de l'API publique
description: Retrouvez modules, signatures principales, retours et règles de durée de vie.
section: Référence
kind: api
order: 8
sourceRevision: 2
---

## Modules et en-têtes {#modules}

Les noms publics sont dans `cytexyr`, sauf les structures GPU dans `cytexyr::gpu`.
Incluez `<cytexyr/CyTexyr.h>` pour les outils complets ou les en-têtes individuels
pour le Runtime.

| En-tête sous `cytexyr/` | Interfaces principales |
| --- | --- |
| `core/Status.h`, `PixelFormat.h`, `Types.h` | Status, descriptions de formats et énumérations sérialisées |
| `core/Cpu.h`, `JobSystem.h` | Sélection CPU, tâches série ou multithreads |
| `imageio/Image.h`, `ImageCodec.h` | Stockage d'images, E/S fichier/mémoire et options |
| `process/ColorSpace.h`, `MipGenerator.h` | Transfert, primaires, mips et redimensionnement |
| `process/ChannelPacker.h`, `CubemapTools.h` | Composition de canaux et projections cubemap |
| `cook/TextureCooker.h`, `BlockEncoder.h` | Préparation complète et encodage/décodage de surfaces |
| `cook/CytexWriter.h`, `SvtBaker.h` | Sérialisation, codecs de payloads et préparation des tuiles |
| `runtime/ReadSource.h`, `CytexReader.h` | Sources d'octets, métadonnées `.cytex` et lectures |
| `runtime/Ktx2DdsReader.h` | Métadonnées de conteneur et lecture exacte des sous-ressources |
| `runtime/MipStreamer.h`, `SvtPageTable.h` | Résidence et pages virtuelles |
| `shared/GpuSvtDesc.h` | Structures communes C++/Slang |

## Points d'entrée principaux {#signatures}

```cpp
Status loadImage(const std::filesystem::path& path, Image& out,
                 const ImageLoadOptions& options = {});
Status loadImageFromMemory(std::span<const std::uint8_t> bytes, Image& out,
                           const ImageLoadOptions& options = {});
Status saveImage(const std::filesystem::path& path, const Image& image,
                 const ImageSaveOptions& options = {});
Status generateMipmaps(Image& image, const MipSettings& settings = {});
Status resizeImage(const Image& src, std::uint32_t width, std::uint32_t height,
                   const MipSettings& settings, Image& out);
Status cookTexture(const Image& source, const TexCookSettings& settings,
                   CookedTexture& out);
Status cookToCytex(const Image& source, const TexCookSettings& settings,
                   std::vector<std::uint8_t>& out);
Status readCytexAsset(IReadSource& source, TextureAsset& out);
```

`path` désigne le fichier d'entrée/sortie. Chargement et préparation remplissent
`out` ; la préparation ne modifie pas la source. `generateMipmaps` modifie une
image RGBA32F et conserve le mip 0. L'enregistrement déduit le format de l'extension
par défaut. Les sorties LDR quantifient les valeurs stockées ; appliquez le
transfert voulu aux données linéaires avant enregistrement. Les conteneurs
conservent couches et mips ; les images ordinaires enregistrent le contenu 2D de base.

## Méthodes du lecteur {#reader}

```cpp
Status CytexReader::open(IReadSource& source, ITileDecompressor* decompressor = nullptr);
Status CytexReader::readMipTail(std::vector<std::uint8_t>& tailBlob);
Status CytexReader::readMip(std::uint32_t layer, std::uint32_t mip,
                            std::vector<std::uint8_t>& out);
Status CytexReader::readSvtTile(std::uint32_t tileIndex, std::vector<std::uint8_t>& out);
Status CytexReader::verifyContentHash();
```

La source et le décompresseur éventuel sont empruntés. `asset()` renvoie les
métadonnées possédées par le lecteur. `readMip` prend la couche puis le mip ;
`findSvtTile` prend mip, couche, X, Y et renvoie `UINT32_MAX` si la tuile est
absente. Vérifiez ce résultat avant lecture.

## Erreurs et durées de vie {#errors}

Les opérations pouvant échouer renvoient un `Status` ; testez `ok()` ou la
conversion booléenne explicite. `code()` classe l'erreur et `message()` la
précise. Les codes comprennent `invalidArgument`, `unsupported`, `ioError`,
`corruptData`, `outOfRange`, `outOfMemory`, `notFound` et `internalError`.
`CYTEXYR_RETURN_IF_ERROR` propage l'échec depuis une fonction renvoyant `Status`.
Les erreurs de données passent par ces retours.

Images et vecteurs possèdent leurs octets. Spans, sources mémoire et pointeurs
des réglages empruntent leur stockage ; gardez-le en vie pendant l'utilisation.
Le système de tâches et les normal maps Toksvig doivent survivre à l'appel de
traitement. Le moteur conserve les tampons d'upload jusqu'à la fin de la copie
GPU. Consultez les [sources du runtime](doc:runtime#sources).
