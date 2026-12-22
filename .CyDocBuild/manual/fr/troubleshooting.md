---
id: troubleshooting
title: Dépannage
description: Diagnostiquez compilation, couleurs incorrectes, formats absents et problèmes de streaming.
section: Référence
order: 9
sourceRevision: 2
---

## Compilation ou paquet introuvable {#build}

Si le générateur Visual Studio est indisponible, installez les outils C++ ou
choisissez le preset Ninja portable avec un environnement compilateur configuré.
Si `find_package` échoue, installez CyTexyr et donnez ce dossier à
`CMAKE_PREFIX_PATH`. Faites correspondre architecture et configuration ; les
bibliothèques Debug portent le suffixe `d`. ARM64EC demande une implémentation
distincte et est explicitement refusé.

## Image ou format GPU non pris en charge {#unsupported}

Consultez `Status::code()` et `message()`. ASTC exige le backend optionnel. DDS
ne représente pas ASTC ; utilisez KTX2 ou `.cytex`. La supercompression KTX2
(Basis/Zstd) n'est pas lue. L'encodage BC2 et BC4/BC5 signé est absent. La sortie
PNG est 8 bits ; choisissez EXR pour le flottant. Un format lisible n'est pas
nécessairement encodable.

## Mips sombres, normales incorrectes ou scintillement spéculaire {#appearance}

Vérifiez d'abord la déclaration couleur de la source. L'albédo doit utiliser son
véritable espace ; normales, masques et ORM doivent être `ColorSpace::data`.
Le filtrage linéaire précède l'encodage du transfert. Appelé avec un filtre,
`resizeImage` travaille sur les valeurs stockées ; la variante avec un `MipSettings`
travaille en lumière linéaire. Une frange sombre autour de couleurs prémultipliées
signale une double pondération par l'alpha : coupez `alphaWeighting`.

Choisissez l'usage normal pour filtrer les vecteurs correctement. BC5 demande la
reconstruction de Z dans le shader. Pour le scintillement de rugosité, fournissez
une normal map Toksvig de mêmes dimensions et le bon canal. Pour le feuillage
qui rétrécit, alignez `alphaCutoff` avec le moteur et activez la préservation de
couverture. Vérifiez l'ordre des faces et la correction des bords des cubemaps.

## Contenu chargé absent ou périmé {#streaming}

Gardez la source de lecture en vie et vérifiez les plages exactes. Assurez-vous
que le tail est résident et que le LOD minimum du moteur respecte la chaîne
disponible. Appelez `onMipLoaded` / `onTileLoaded` seulement après traitement réussi
du chargement/transfert. Ne réutilisez pas une mémoire évincée encore visible au rendu.

Pour le SVT, vérifiez les slots de texture du feedback, la valeur vide `0xFFFFFFFF`,
les dimensions avec bordures, les transferts de page table et les barrières.
Comparez `translate` sur CPU au shader. Stockez les entrées pak sans compression
globale et préservez l'alignement initial sur 4 Kio.

## Le lecteur signale des données corrompues {#corrupt}

Préparez à nouveau l'image originale, comparez les tailles et lancez
`verifyContentHash()` dans un parcours de diagnostic. Confirmez le majeur 1 et
l'intégrité des octets après transfert/stockage. Un codec personnalisé demande un
`ITileDecompressor` correspondant. Ne désactivez pas les contrôles de plages pour
accepter un fichier incohérent.

Signalez les problèmes reproductibles dans le
[suivi des problèmes](https://github.com/MrMybal/CyTexyr/issues), avec options de
build, plateforme, erreur exacte et petit exemple sans données privées.
