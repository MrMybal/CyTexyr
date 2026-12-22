---
id: cooking
title: Préparer les textures
description: Préparez images, normal maps, matériaux ORM et cubemaps HDR.
section: Outils de textures
order: 2
sourceRevision: 2
---

## Première texture {#quickstart}

Lancez `cytexyr_cli` depuis le dossier installé `bin/`, ou ajoutez ce dossier au
PATH. Créez une image synthétique, préparez-la et inspectez le résultat :

```sh
cytexyr_cli synth demo.png --kind gradient --size 256
cytexyr_cli cook demo.png demo.cytex --usage albedo
cytexyr_cli inspect demo.cytex
cytexyr_cli export-png demo.cytex preview.png --mip 0 --layer 0
```

Le fichier préparé contient une chaîne complète de mips et des blocs BC7 sRGB sur
PC. L'inspection affiche les dimensions, le format, l'espace couleur et les
métadonnées. L'aperçu décode le mip sélectionné pour contrôler visuellement l'asset.

## Utiliser le pipeline C++ {#cpp}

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

Liez `CyTexyr::CyTexyr`. Les réglages par défaut ciblent le PC, utilisent la qualité
normale, des mips Kaiser et une dimension maximale de 64 pour le mip tail.
`cookTexture` renvoie plutôt un `CookedTexture` pour poursuivre le traitement ;
`cookToKtx2` sérialise au format KTX2.

## Textures de matériaux {#materials}

```sh
cytexyr_cli cook rock_normal.png rock_normal.cytex --usage normal
cytexyr_cli pack-orm ao.png roughness.png metallic.png rock_orm.cytex --toksvig rock_normal.png
cytexyr_cli cook leaves.png leaves.cytex --usage albedo --alpha-coverage 0.5
```

L'usage normal sélectionne BC5 sur PC et active la renormalisation des normales.
ORM signifie R = occlusion ambiante, G = rugosité, B = métal. Passez `-` pour une
source ORM absente. La normal map Toksvig doit avoir les mêmes dimensions que
l'image ; elle augmente la rugosité des mips grossiers, et `--max-size` la réduit
avec l'image. Utilisez le même seuil de couverture alpha que le test alpha de votre
moteur. Les couleurs des images albédo et interface sont pondérées par l'alpha ;
passez `--no-alpha-weight` si elles sont prémultipliées ou si l'alpha n'est pas une
opacité.

## HDR et cubemaps {#hdr}

```sh
cytexyr_cli hdri-to-cubemap sky.exr sky.cytex --size 512
```

Les environnements HDR sélectionnent BC6H UF16 sur PC. L'ordre des faces est +X,
-X, +Y, -Y, +Z, -Z. Le cooker conserve les primaires linéaires de la source sauf
surcharge explicite dans les réglages C++. Choisissez BC6H signé explicitement
si les valeurs négatives sont nécessaires.

## Sortie et effort d'encodage {#options}

| Option CLI | Signification |
| --- | --- |
| `--format bc7_srgb` | Imposer le format GPU |
| `--platform pc\|android\|apple` | Choisir la politique de formats |
| `--quality fast\|normal\|high` | Régler l'effort d'encodage |
| `--filter box\|triangle\|kaiser\|lanczos3` | Choisir le filtre des mips |
| `--wrap` | Répéter les bords de la texture |
| `--no-mips` | Conserver seulement le niveau de base |
| `--max-size N` | Réduire le plus grand côté à N s'il est plus grand |
| `--no-alpha-weight` | Ne pas pondérer les couleurs albédo/interface par l'alpha |
| `--threads N` | Régler les workers ; les octets restent déterministes |
| `--tail-max N` | Régler le seuil du mip tail classique |
| `--svt 128\|256` / `--svt-border 4\|8` | Préparer les tuiles virtuelles `.cytex` |

Utilisez `.cytex` pour le streaming et le SVT, `.ktx2` pour l'échange de textures
ou `.dds` pour les formats DXGI pris en charge. DDS ne contient pas d'ASTC. Les
payloads SVT appartiennent à `.cytex` ; KTX2 ne les représente pas. Consultez les
[conteneurs](doc:containers#layout).

Comparez des images de mêmes dimensions avec `cytexyr_cli psnr reference.png
preview.png`, en ajoutant `--alpha` pour inclure l'alpha. Le dossier `examples/`
couvre l'inspection, les matériaux PBR, les cubemaps HDR et une simulation de streaming SVT.
