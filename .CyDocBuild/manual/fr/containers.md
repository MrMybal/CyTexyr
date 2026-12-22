---
id: containers
title: Conteneurs et format binaire
description: Comprenez la disposition et les métadonnées de .cytex 1.0, DDS et KTX2.
section: Runtime
parent: runtime
order: 6
sourceRevision: 2
---

## Disposition .cytex {#layout}

Les entiers sont little-endian et les offsets absolus depuis le début du fichier.
L'en-tête de 64 octets précède une disposition de 32 octets, des entrées mip de
40 octets et des entrées SVT de 32 octets. L'index mip est `layer * mipCount + mip`.
Les tuiles sont triées par couche, mip, Y puis X.

```text
0            en-tête de 64 octets
64           disposition de 32 octets
96           répertoire des mips, puis des tuiles éventuelles
align 16     mip tail contigu, sous-ressources alignées sur 16 octets
align 4096   mips de haute résolution, du grossier au fin
align 4096   payloads des tuiles SVT éventuelles
```

Le tail résident regroupe les petits mips de toutes les couches pour une lecture
initiale unique. Chaque mip/couche de haute résolution et chaque tuile SVT dispose
d'une plage indépendante alignée sur 4 Kio.

## Champs de l'en-tête {#header}

| Offset | Type | Champ |
| --- | --- | --- |
| 0 | char[8] | Signature `CYTEXYR\x01` |
| 8 / 10 | u16 / u16 | Majeur 1 / mineur 0 |
| 12 / 16 / 20 / 24 | u32 chacun | Largeur, hauteur, profondeur, nombre total de couches |
| 28 / 30 | u16 / u16 | Nombre de mips, premier mip du tail |
| 32 | u32 | `PixelFormat` |
| 36 / 37 / 38 / 39 | u8 chacun | Espace couleur, dimension, usage, codec du payload |
| 40 / 42 | u16 / u16 | Taille de tuile, largeur de bordure |
| 44 | u32 | Nombre de tuiles |
| 48 | u64 | Hash de contenu XXH64 |
| 56 / 60 | u32 / u32 | Taille du répertoire, drapeaux (bit 0 = SVT) |

La taille du répertoire vaut `32 + 40 * layers * mips + 32 * tileCount`. La
disposition contient `u64 mipTailOffset, mipTailSize, fileSize` et
`u32 mipEntryCount, svtEntryCount`.

Une entrée mip contient `u64 offset, storedSize, rawSize`, `u32 width, height,
depth`, `u16 mip, flags`. Le bit 0 indique le tail ; le bit 1 un niveau tuilé
(sans payload de mip entier). Une entrée tuile contient `u64 offset`,
`u32 storedSize, rawSize`, `u16 mip, layer, tileX, tileY`, `u32 flags, reserved`.

## Intégrité et compatibilité {#integrity}

Le hash XXH64 utilise la graine 0 sur `[0,48)` puis `[56,fin)`, en excluant son
propre champ. Les lecteurs vérifient signature, majeur, dimensions, nombre de mips,
énumérations, répertoire, limites des payloads et accord de la dimension avec les
couches, la profondeur et les faces. Ils rejettent un majeur
incompatible ou des données incohérentes avec un `Status` d'erreur. Les valeurs
d'énumérations sérialisées sont stables ; les nouvelles s'ajoutent à la fin.

`storedRaw` utilise la même taille brute et stockée. Les codecs personnalisés
gardent un payload indépendant par mip/tuile. Consultez la
[compression des payloads](doc:compression#payloads).

## DDS et KTX2 {#interchange}

La sortie DDS utilise l'extension DX10 et les identifiants DXGI. Les lecteurs
acceptent aussi les FourCC et masques de canaux historiques pris en charge.
DDS ne contient pas d'ASTC. Les fichiers historiques n'indiquent pas leur espace
couleur (`ContainerInfo::colorSpaceStated` vaut false) : `loadImage` les prend comme
sRGB pour les usages albédo et interface, comme linéaires sinon. Sans masque alpha,
leur alpha est opaque.

KTX2 utilise l'identifiant Vulkan, un descripteur de format et les clés
`CyTexyr.colorSpace`, `CyTexyr.usage`, `KTXwriter`. Les niveaux sont stockés du
plus petit au plus grand, alignés sur `lcm(octets par bloc, 4)`, avec couches et
faces dans chaque niveau. Un format ou un transfert sRGB sans primaires indiquées
est lu comme `srgb`. La supercompression, dont Basis et Zstd, est absente.
Les lecteurs runtime donnent les métadonnées et les plages exactes des
sous-ressources sans décoder les images.
