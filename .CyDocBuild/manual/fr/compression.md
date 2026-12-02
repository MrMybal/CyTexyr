---
id: compression
title: Compression par blocs
description: Choisissez les formats GPU selon le temps d'encodage, la qualité et la cible.
section: Outils de textures
parent: cooking
order: 4
sourceRevision: 1
---

## Choisir un format {#formats}

| Format | Bloc | Usage et sélection automatique sur PC |
| --- | --- | --- |
| BC1 | 4×4, 8 octets | Couleur compacte ; sélection explicite |
| BC3 | 4×4, 16 octets | Couleur avec alpha ; sélection explicite |
| BC4 UNORM | 4×4, 8 octets | Masque ou rugosité |
| BC5 UNORM | 4×4, 16 octets | Normale X/Y |
| BC6H UF16 / SF16 | 4×4, 16 octets | HDR ; sélection automatique non signée |
| BC7 | 4×4, 16 octets | Albédo/interface sRGB ; ORM/générique UNORM |
| ASTC | 4×4, 5×5, 6×6 ou 8×8, 16 octets | Formats mobiles optionnels LDR/sRGB/HDR |

La prise en charge GPU dépend de la plateforme consommatrice. `selectTextureFormat`
applique une politique sans interroger le pilote graphique. Android/Apple utilisent
ASTC 4×4 si le backend est compilé ; sinon la politique utilise RGBA8 ou RGBA16F
non compressé. Une LUT 3D utilise RGBA16F sur PC.

## Qualité et déterminisme {#quality}

`EncodeQuality::fast`, `normal` et `high` règlent l'effort. Augmentez-le si les
artefacts sont gênants, puis décodez et comparez à l'original. `encodeSurface`
répartit les lignes de blocs indépendantes via un `IJobSystem` ; des entrées et
réglages identiques donnent les mêmes octets en exécution série ou parallèle.

BC1/3/4/5 utilisent rgbcx ; BC7 utilise bc7enc. L'encodeur BC6H original gère le
HDR signé et non signé. Le décodage utilise bcdec et astc-encoder pour ASTC si
activé. BC2 et BC4/BC5 signés ne sont pas encodables ; les données signées prises
en charge restent lisibles.

## Activer ASTC {#astc}

```sh
cmake --preset windows-x64-astc
cmake --build --preset windows-x64-astc
ctest --preset windows-x64-astc
```

Vous pouvez aussi définir `CYTEXYR_ENABLE_ASTC=ON`. Vérifiez
`isAstcEncoderAvailable()` ou la variable CMake exportée `CyTexyr_ASTC_ENABLED`.
Une demande explicite d'ASTC sans backend renvoie une erreur. Choisissez KTX2 ou
`.cytex` pour ASTC ; DDS ne le représente pas. Redistribuez la notice Apache-2.0
avec les binaires contenant le backend optionnel.

## Compression supplémentaire des payloads {#payloads}

L'encodage des blocs GPU et la compression des payloads du conteneur sont deux
étapes distinctes. Le codec `.cytex` fourni est `storedRaw` : les blocs sont prêts
au transfert GPU. `ITileCompressor` et `ITileDecompressor` permettent des codecs
personnalisés indépendants par mip/tuile. L'identifiant CyFold est réservé ; aucune
implémentation CyFold n'est incluse.
