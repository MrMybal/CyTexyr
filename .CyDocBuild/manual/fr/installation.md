---
id: installation
title: Compiler et installer
description: Compilez la bibliothèque C++, installez son paquet CMake et liez une application.
section: Premiers pas
parent: overview
order: 1
sourceRevision: 2
---

## Prérequis {#requirements}

Utilisez CMake 3.24+, un compilateur C++20 et Python 3 pour les scripts. Les presets
Windows utilisent Visual Studio 2022 avec les outils C++. Les presets portables
utilisent Ninja et une chaîne GCC/Clang adaptée. Les dépendances d'images/encodeurs
sont vendoriées ; le build par défaut ne télécharge rien. Le [suivi optionnel](doc:tracing#build)
peut récupérer le dépôt privé CyInsightLib. La lecture du manuel ne demande pas Node.js.

## Compiler les sources {#build}

```sh
git clone https://github.com/MrMybal/CyTexyr.git
cd CyTexyr
cmake --preset windows-x64-tests
cmake --build --preset windows-x64-tests
ctest --preset windows-x64-tests
cmake --install build/windows-x64-tests --config Release --prefix build/install
```

Ces commandes compilent les bibliothèques, la CLI, les exemples et les tests, puis
installent le résultat dans `build/install`. Sur Linux/macOS, remplacez le preset
par `portable-tests` pour la configuration, le build et les tests, puis utilisez
`build/portable-tests` pour l'installation. Ces presets restent à valider sur votre cible.

Le script Python trouve CMake dans les emplacements Windows courants :

```sh
python scripts/build.py --tests --examples --config Release --install build/install
```

## Choisir les options {#options}

| Option | Défaut | Effet |
| --- | --- | --- |
| `CYTEXYR_BUILD_CLI` | ON | Compiler `cytexyr_cli` |
| `CYTEXYR_BUILD_TESTS` | OFF | Compiler les tests de régression et de contrat |
| `CYTEXYR_BUILD_EXAMPLES` | OFF | Compiler les quatre exemples d'intégration |
| `CYTEXYR_BUILD_MEASUREMENTS` | OFF | Compiler les mesures de performances |
| `CYTEXYR_ENABLE_SIMD` | ON | Compiler les noyaux spécialisés avec sélection à l'exécution |
| `CYTEXYR_ENABLE_AVX512` / `CYTEXYR_ENABLE_SVE` | ON | Autoriser ces backends optionnels sur les cibles adaptées |
| `CYTEXYR_ENABLE_ASTC` | OFF | Compiler le backend ASTC sous Apache-2.0 |
| `CYTEXYR_SANITIZE_ADDRESS` | OFF | Activer les outils de détection d'erreurs mémoire du compilateur |
| `CYTEXYR_TRACE` | OFF | Instrumenter CyTexyr avec un runtime CyInsightLib commun |

Passez `-DOPTION=ON` ou `-DOPTION=OFF` à la configuration. Les presets
`windows-x64-scalar` et `windows-x64-astc` couvrent deux variantes courantes.
Android ARM64 utilise `scripts/build_android.py` et la chaîne NDK fournie.

## Lier une application {#consume}

```cmake
cmake_minimum_required(VERSION 3.24)
project(TextureConsumer LANGUAGES CXX)
find_package(CyTexyr 0.1 CONFIG REQUIRED)
add_executable(texture_tool main.cpp)
target_link_libraries(texture_tool PRIVATE CyTexyr::CyTexyr)
```

Configurez l'application avec `-DCMAKE_PREFIX_PATH=<préfixe-installation>`, en
remplaçant ce chemin par votre véritable dossier d'installation. Pour une
application limitée à la lecture, liez `CyTexyr::Runtime`. Les bibliothèques Debug
portent le suffixe `d`.

Le paquet expose `CyTexyr_INCLUDE_DIR`, `CyTexyr_SHARED_HEADERS_DIR`,
`CyTexyr_SHADERS_DIR` et `CyTexyr_ASTC_ENABLED`. Les en-têtes sont dans `include/`,
les bibliothèques dans `lib/`, la CLI dans `bin/`, et la documentation, les shaders
et les notices dans `share/CyTexyr/`. Redistribuez le dossier `Documentation/` complet.
