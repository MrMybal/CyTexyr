---
id: svt
title: Sparse Virtual Texturing
description: Préparez des tuiles avec bordures et pilotez un cache physique par feedback.
section: Runtime
parent: runtime
order: 7
sourceRevision: 2
---

## Préparer les assets tuilés {#bake}

```sh
cytexyr_cli cook terrain.png terrain.cytex --svt 128 --svt-border 4 --wrap
```

Choisissez une tuile de 128 ou 256 et une bordure de 4 ou 8. Le payload mesure
`(tileSize + 2 * border)` sur chaque axe. Les bordures copient les texels voisins
du même mip, en répétant ou limitant les coordonnées selon le réglage. Les niveaux
plus grands que la tuile sont tuilés ; les autres forment le mip tail résident.
Utilisez `.cytex` pour conserver les payloads et métadonnées des tuiles.

## Allouer les ressources du moteur {#resources}

Créez un cache physique de `physicalTilesX * physicalTilesY` emplacements.
Chaque emplacement reçoit une tuile avec bordures. Prévoyez une texture normale
pour le tail résident, un tampon de page table, les entrées `GpuSvtMipInfo` et le
`GpuSvtTextureDesc` de 64 octets. Récupérez-les via `SvtPageTable::pageEntries()`,
`mipInfos()` et `gpuDesc()` après initialisation.

Les entrées de page regroupent X du slot (12 bits), Y (12), mip présent (5) et
résidence (1). Une page virtuelle pointe vers son ancêtre résident le plus fin ;
sans ancêtre, le shader utilise le tail.

## Boucle par image {#frame-loop}

1. Produisez le feedback GPU avec `svtMakeFeedbackWord` ; initialisez les mots inutilisés à `0xFFFFFFFF`.
2. Rapatriez le feedback sur CPU, appelez `beginFrame()` puis `addFeedback(words)`.
3. Appelez `update(requests)` pour choisir les slots libres ou LRU, mips grossiers d'abord.
4. Lisez `offset` / `storedSize` de chaque requête et transférez vers son slot physique.
5. Appelez `onTileLoaded(request)` avec la requête entière quand le payload est
   disponible pour le rendu ; son champ `generation` permet d'ignorer une requête tardive.
6. Récupérez `takeDirtyEntries()` et actualisez la page table GPU.

`maxRequestsPerUpdate` limite les demandes par appel. Les pages voulues pendant
l'image courante ne sont pas évincées. Synchronisez copies de tuiles, changements
de page table et rendu. Gardez toujours le tail résident comme repli.

## Traduction dans le shader {#shader}

Compilez `CyTexyrShared.slang` dans le moteur et liez les ressources précédentes.
`svtComputeMipFromGradients` choisit le mip virtuel. `svtTranslate` renvoie les UV
physiques et l'état de résidence ; échantillonnez le cache au mip 0 si la page
est présente, sinon le tail au niveau `lod - tiledMipCount`.

Une tuile plus grossière qui en remplace une autre s'adresse depuis sa propre
origine, jusqu'à un texel dans sa bordure. Un shader qui a sa propre copie de la
traduction doit faire de même.

Adaptez filtrage et anisotropie à la largeur de bordure pour rester dans chaque
slot. `SvtPageTable::translate` fournit le miroir CPU utile au diagnostic.
`SvtStreamingSimulation.cpp` illustre la planification avec un cache simulé ;
les transferts GPU et le rendu du feedback appartiennent à votre moteur.
