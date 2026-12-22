---
id: runtime
title: Intégration du runtime
description: Lisez les plages d'octets exactes et planifiez la résidence des textures.
section: Runtime
order: 5
sourceRevision: 2
---

## Lire une texture {#read}

Liez `CyTexyr::Runtime`. Cette couche ne dépend ni des codecs d'images ni des encodeurs.

```cpp
#include <cytexyr/runtime/CytexReader.h>
#include <memory>
#include <vector>

cytexyr::Status readTail() {
    std::unique_ptr<cytexyr::FileReadSource> source;
    CYTEXYR_RETURN_IF_ERROR(cytexyr::FileReadSource::open("demo.cytex", source));
    cytexyr::CytexReader reader;
    CYTEXYR_RETURN_IF_ERROR(reader.open(*source));
    std::vector<std::uint8_t> tail;
    CYTEXYR_RETURN_IF_ERROR(reader.readMipTail(tail));
    // Transférer/copier les sous-ressources avant la destruction des objets locaux.
    return cytexyr::Status::success();
}
```

L'ouverture lit l'en-tête de 64 octets et le répertoire en deux requêtes. Le mip
tail demande une seule requête. `asset()` décrit dimensions, couches, format et
plages d'octets. `tailSubresource(tail, layer, mip)` renvoie une vue dans le tail
du codec brut ; le vecteur doit survivre à la vue. `readMip` et `readSvtTile`
renvoient un payload individuel. `verifyContentHash()` relit tout le fichier :
évitez cet appel dans les chargements sensibles à la latence.

## Fournir fichiers, mémoire ou plages de pak {#sources}

`IReadSource` expose `size()` et `read(offset, dst, bytes)`. Implémentez des lectures
exactes, sûres entre threads, et renvoyez `outOfRange` pour une plage invalide.
Gardez la source en vie tant qu'un lecteur l'utilise. `MemoryReadSource` emprunte
également son tampon.

Un adaptateur pak traduit l'offset local en `entryOffset + offset`. Stockez les
entrées `.cytex` sans compression globale et alignez leur début sur 4 Kio pour
préserver les lectures indépendantes et alignées des mips/tuiles. Utilisez
`CountingReadSource` pour mesurer les requêtes lors du profilage.

## Planifier la résidence des mips {#streaming}

1. Ouvrez la texture, transférez le tail contigu et enregistrez l'asset dans `MipStreamer`.
2. Fixez le budget GPU. Calculez le mip voulu avec `computeDesiredMip` depuis la
   taille projetée, puis appelez `setDesiredMip` avec le handle et la priorité.
3. Appelez `update(loads, evictions)` et lisez les plages de chaque `MipLoadRequest`.
4. Transférez le mip terminé, appelez `onMipLoaded`, puis abaissez le LOD minimum du moteur.
5. Avant de réutiliser la mémoire évincée, relevez le LOD minimum à un niveau résident.

Signalez chaque chargement une fois, avec `onMipLoaded` ou `onMipLoadFailed`, même
si la texture a été retirée entre-temps : son handle n'est pas donné à une autre
texture avant cela.

Un mip voulu fractionnaire qui oscille autour d'un entier ne recharge rien : un mip
est libéré quand le niveau voulu est plus grossier de `releaseMargin` (0,25). Les
niveaux entiers s'appliquent tels quels. Si la mémoire manque, un mip n'est évincé
que si cela libère assez de place pour le chargement.

Le planificateur demande les niveaux grossiers avant les fins et maintient une
chaîne résidente contiguë. Il planifie les E/S et la mémoire ; l'application gère
les lectures asynchrones, la synchronisation GPU et la fin des transferts.

## Connecter le moteur de rendu {#renderer}

Convertissez `PixelFormat` via `pixelFormatInfo(format).vkFormat` ou `.dxgiFormat`
selon la cible. Les payloads contiennent des blocs contigus en ordre de lignes.
Respectez l'espace couleur, le format sRGB, les couches, les mips et l'ordre des faces.

Pour le SVT, incluez `CyTexyrShared.slang` depuis `CyTexyr_SHADERS_DIR/cytexyr/`
et ajoutez `CyTexyr_SHARED_HEADERS_DIR` aux chemins d'inclusion des shaders.
Compilez cet en-tête dans votre chaîne de shaders avant d'utiliser ses fonctions.
Les structures C++ partagent leur disposition avec Slang ; le moteur gère les bindings.
