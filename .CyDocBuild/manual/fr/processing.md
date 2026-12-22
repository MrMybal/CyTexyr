---
id: processing
title: Couleur et mipmaps
description: Préservez couleurs, normales, rugosité et alpha pendant le filtrage.
section: Outils de textures
parent: cooking
order: 3
sourceRevision: 2
---

## Espaces couleur {#color}

Chaque `Image` et `TextureAsset` porte un `ColorSpace`. Le chargement LDR utilise
sRGB par défaut ; HDR/EXR utilise un espace linéaire ; les conteneurs portent leurs
métadonnées. Corrigez une mauvaise déclaration avec `ImageLoadOptions` avant traitement.

| Espace | Primaires et transfert | Données typiques |
| --- | --- | --- |
| `linear` | Rec.709, D65, linéaire | Couleur de scène linéaire et HDR |
| `srgb` | Rec.709, D65, transfert sRGB | Albédo et interface |
| `acesCg` | AP1, environ D60, linéaire | Contenu ACEScg |
| `rec2020` | BT.2020, D65, linéaire | Couleur à large gamut |
| `displayP3` / `displayP3Linear` | P3-D65, transfert sRGB / linéaire | Contenu Display P3 |
| `data` | Aucune transformation couleur | Normales, masques, ORM et rugosité |

`convertColorSpace` comprend la conversion des primaires et l'adaptation du blanc
Bradford. L'alpha ne subit pas de conversion couleur. Déclarez les textures de
données comme telles : une correction gamma change leur signification numérique.

## Filtrage en lumière linéaire {#filtering}

Le cooker convertit en float32 linéaire, réduit éventuellement l'image, génère les
mips, encode le transfert de sortie puis compresse les blocs. `generateMipmaps`
travaille en `rgba32Float` et gère le transfert des images déclarées comme couleur.
Avec un `MipSettings`, `resizeImage` réduit toutes les couches comme on construit un
mip. La variante qui prend un filtre travaille sur les valeurs stockées de la
couche 0 ; convertissez-les en linéaire avant de l'appeler.

Box fournit une moyenne compacte, Triangle un filtre triangulaire, Kaiser le
filtre net par défaut et Lanczos3 un sinc fenêtré. Les dimensions quelconques,
tableaux et mips 3D sont pris en charge. `ValueClamp::automatic` limite les valeurs
à l'intervalle du niveau de base pour contrôler les oscillations, et `resizeImage`
reste dans l'intervalle de sa source. Choisissez `MipWrap::wrap` pour les textures
répétées, sinon `clamp`. Un texel NaN compte pour 0 et un texel infini pour 65504 :
un seul ne se répand plus dans les petits mips.

Les noyaux scalaire, SSE2, AVX2, AVX-512, NEON et SVE sont sélectionnés à
l'exécution lorsqu'ils sont compilés pour la cible. L'ordre strict des opérations
maintient un résultat déterministe entre backends et nombres de workers.

## Normales et rugosité {#normal-maps}

Définissez `TextureUsage::normalMap`, ou activez `MipSettings::normalMap` pour
générer directement les mips. Les vecteurs sont décodés, filtrés avant normalisation
puis renormalisés à chaque niveau. `normalsUnorm` décrit le stockage courant
`n * 0.5 + 0.5`. BC5 stocke X/Y ; reconstruisez Z dans le shader :

```hlsl
float2 xy = sampleRG * 2.0 - 1.0;
float z = sqrt(max(0.0, 1.0 - dot(xy, xy)));
```

Pour l'anti-aliasing spéculaire, affectez une normal map de mêmes dimensions à
`MipSettings::toksvigNormalMap`. `roughnessChannel` vaut 1 par défaut (G d'ORM) et
`toksvigStrength` vaut 1. Le filtre augmente la rugosité selon la dispersion des
normales. Gardez l'image référencée en vie pendant tout l'appel.

## Alpha, cubemaps et assemblage des canaux {#alpha-cubes}

Activez `preserveAlphaCoverage` et donnez à `alphaCutoff` le seuil du moteur.
CyTexyr ajuste l'alpha de chaque mip pour conserver la proportion de texels
passant le test au niveau de base. C'est utile pour le feuillage et les grillages ;
ce traitement est distinct du mélange alpha.

Pour les usages albédo et interface, `MipSettings::alphaWeighting` pondère les
couleurs par l'alpha : ce que cachent les texels transparents n'assombrit plus les
texels visibles au loin. Choisissez `AlphaWeighting::off` pour des couleurs
prémultipliées ou quand l'alpha n'est pas une opacité, et `on` pour les autres
usages. Les couches d'alpha constant ne changent pas.

Les cubemaps suivent +X, -X, +Y, -Y, +Z, -Z. `cubemapEdgeFix` moyenne les bords et
coins correspondants après filtrage. `equirectToCubemap` et `cubemapToEquirect`
convertissent les projections HDRI, en lumière linéaire comme la correction des
bords : les images sRGB sont décodées puis encodées à nouveau. `packChannels` accepte sources, constantes
et inversion ; `packOrm` place AO/rugosité/métal dans RGB. Les fonctions de swizzle
et de prémultiplication alpha travaillent sur des images `rgba32Float`.
