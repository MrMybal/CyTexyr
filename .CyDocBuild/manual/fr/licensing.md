---
id: licensing
title: Licences et redistribution
description: Identifiez la licence du projet et les notices nécessaires selon la couche utilisée.
section: Référence
order: 10
sourceRevision: 2
---

## Licence de CyTexyr {#project}

CyTexyr utilise la licence MIT, Copyright (c) 2026 MrMybal CyberAlien.
Le texte complet figure dans `LICENSE` à la racine du dépôt et sous
`share/CyTexyr/` après installation. Conservez-le lors de la redistribution du code couvert.

## Composants C++ fournis {#components}

| Composant | Conditions | Périmètre |
| --- | --- | --- |
| stb_image 2.32 / stb_image_write 1.18 | MIT ou domaine public / Unlicense | Codecs d'images ImageIo |
| tinyexr, copie basis_universal épinglée | BSD-3-Clause et notice OpenEXR | EXR dans ImageIo |
| miniz 3.1.0 | MIT | Backend deflate d'ImageIo |
| bc7enc_rdo, révision épinglée | MIT ou Unlicense pour les fichiers retenus | Encodeurs BC1/3/4/5/7 de Cook |
| bcdec 0.985 | MIT ou Unlicense | Décodage des blocs dans Cook |
| astc-encoder 5.3.0 | Apache-2.0 | Cook, seulement si ASTC est activé |

`third_party/manifest.json` précise les révisions amont et les hashes des fichiers.
Les notices complètes sont dans `third_party/licenses/` et s'installent sous
`share/CyTexyr/licenses/`. Un consommateur limité au Runtime ne lie aucun de ces
composants C++. Les outils contenant ImageIo/Cook doivent fournir les notices des
composants inclus ; ASTC reste optionnel. Le tableau est un index et ne remplace
pas les textes complets.

## Lecteur de documentation {#reader}

Le manuel HTML fourni utilise CyDoc 0.2.0 (MIT). Sa distribution conserve les
notices des dépendances dans `Documentation/DocData/` ; préservez le dossier complet.
Le générateur CyDoc est un outil de développement distinct et ne dépend pas du
runtime C++. Node.js sert uniquement à régénérer le manuel. Aucun moteur de média
optionnel n'est activé dans cet export textuel.

## Profilage optionnel {#tracing}

CyInsightLib 0.1.1 utilise la licence MIT, Copyright (c) 2026 Cyberalien. Cette
dépendance intervient seulement avec `CYTEXYR_TRACE=ON` ; sa notice accompagne le
paquet récupéré et le fichier `DocData/assets/licenses/CyInsightLib.LICENSE.txt`
du manuel. Conservez-la en distribuant le runtime de profilage. Aucun codec vendorié n'est instrumenté.
