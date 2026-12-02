---
id: overview
title: CyTexyr
description: Préparez des textures GPU et chargez-les progressivement dans votre application C++.
section: Premiers pas
order: 0
sourceRevision: 2
---

## Rôle de CyTexyr {#purpose}

CyTexyr 0.1.0 est une bibliothèque de textures C++20 autonome de l'écosystème
Cyngine. Elle charge les images, gère les couleurs, génère les mipmaps, encode
les blocs GPU et stocke les textures dans le conteneur de streaming `.cytex` 1.0.
Le runtime lit ces données et planifie la résidence des mips ou des tuiles de
Sparse Virtual Texturing (SVT).

Utilisez-la dans un outil de préparation d'assets, un éditeur de matériaux, une
visionneuse ou le chargeur de textures d'un moteur. CyTexyr fournit les octets
prêts au transfert ; votre moteur crée les ressources GPU, transfère les données,
applique les barrières et produit le feedback. Aucun en-tête d'API graphique n'est inclus.

## Choisir un parcours {#workflows}

| Objectif | Point de départ |
| --- | --- |
| Compiler et installer la bibliothèque | [Installation](doc:installation#build) |
| Préparer des images PNG, EXR ou autres | [Préparation des textures](doc:cooking#quickstart) |
| Préserver normales, rugosité et alpha | [Couleur et mipmaps](doc:processing#normal-maps) |
| Choisir BCn ou ASTC | [Compression par blocs](doc:compression#formats) |
| Charger une texture depuis un fichier ou un pak | [Intégration du runtime](doc:runtime#read) |
| Charger progressivement une grande texture virtuelle | [Sparse Virtual Texturing](doc:svt#bake) |
| Retrouver les interfaces et les erreurs | [API publique](doc:api#modules) |
| Capturer les temps et l'activité des workers | [Profilage CyInsightLib](doc:tracing#build) |

## Couches de la bibliothèque {#layers}

| Cible CMake | Responsabilité |
| --- | --- |
| `CyTexyr::Runtime` | Lecteurs `.cytex`, DDS et KTX2, dispatch CPU, tâches, streaming de mips et planification SVT ; bibliothèque standard C++ uniquement |
| `CyTexyr::ImageIo` | Runtime, stockage d'images et lecture/écriture PNG/JPG/TGA/BMP/HDR/EXR/DDS/KTX2/`.cytex` |
| `CyTexyr::Cook` | ImageIo, traitement des couleurs, mipmaps, encodage par blocs et préparation des textures |
| `CyTexyr::CyTexyr` | Cible regroupant les trois couches |

Liez seulement Runtime dans un jeu qui consomme des textures préparées. Utilisez
la cible complète dans les outils qui importent et préparent les images sources.
Le suivi optionnel ajoute un runtime CyInsightLib partagé ; le build normal
conserve les dépendances indiquées ci-dessus.

## Compatibilité et périmètre {#limits}

Les builds Windows x64 et une compilation croisée Android ARM64 sont documentés
pour la version 0.1.0. Les presets Linux/macOS sont fournis ; ces plateformes et
l'exécution ARM64 restent à valider sur cible. ARM64EC est refusé à la configuration.
L'en-tête Slang partagé doit être compilé dans la chaîne de shaders du moteur consommateur.

Seuls les payloads de blocs GPU bruts sont fournis ; l'identifiant CyFold réserve
une intégration future. L'encodage BC2 et BC4/BC5 signé, la supercompression KTX2
et l'écriture PNG 16 bits sont indisponibles. Consultez le
[dépannage](doc:troubleshooting#unsupported) et le
[dépôt](https://github.com/MrMybal/CyTexyr) pour les sources et les problèmes signalés.
