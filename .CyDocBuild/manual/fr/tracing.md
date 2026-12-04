---
id: tracing
title: Débogage et profilage avec CyInsightLib
description: Capturez les opérations CyTexyr et les workers dans une session commune à l'application.
section: Référence
order: 11
sourceRevision: 1
---

## Activer l'instrumentation {#build}

`CYTEXYR_TRACE` vaut OFF par défaut. Le build normal n'utilise ni en-têtes,
ni runtime CyInsightLib, ni accès réseau. Le suivi est indépendant de l'optimisation ;
choisissez Release pour des temps représentatifs ou RelWithDebInfo pour les symboles.

```sh
cmake -S . -B build/trace -DCYTEXYR_TRACE=ON -DCYTEXYR_BUILD_TESTS=ON
cmake --build build/trace --config RelWithDebInfo
ctest --test-dir build/trace -C RelWithDebInfo --output-on-failure
```

Le build réutilise une cible `CyInsightLib::CyInsightLib` existante, puis cherche
un paquet CyInsightLib 0.1.1 installé. Sinon il récupère le dépôt privé à la
révision `bc844721f2c1be0d037cc506be4f7d0d921329a4` et compile un seul runtime partagé.
Utilisez votre gestionnaire d'identifiants Git habituel, sans identifiants dans
les URL CMake. Le paquet récupéré s'installe avec CyTexyr pour les consommateurs instrumentés.

Hors ligne, donnez l'installation commune à `CMAKE_PREFIX_PATH`, ou définissez
`FETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB` vers une copie locale de la révision épinglée.
Le script accepte aussi `python scripts/build.py --trace --tests`.

## Capturer une commande CLI {#cli}

```sh
cytexyr_cli cook albedo.png albedo.cytex --threads 4 --trace capture.cytrace
```

Ajoutez `--trace <chemin>` après une commande. La CLI démarre la session avant
l'opération, rejoint les workers, ferme les portées puis arrête la session avant
de sortir. Elle affiche les nombres d'événements/pertes et les erreurs sur stderr.
Un chemin de capture inaccessible produit un avertissement et laisse l'opération
de texture s'exécuter. Un build sans instrumentation refuse explicitement l'option.
Sans cette option, aucun fichier de capture ni session active n'est créé.

Les captures contiennent temps, emplacements des sources, mesures et diagnostics ;
gardez-les locales avec des assets privés. Les fichiers `.cytrace` sont exclus de Git.

## Intégrer une application hôte {#host}

Les bibliothèques ne démarrent aucune session et n'ouvrent aucun fichier de trace.
L'exécutable possède la session et lie le même runtime compatible que CyTexyr instrumenté :

```cmake
find_package(CyTexyr 0.1 CONFIG REQUIRED)
target_link_libraries(app PRIVATE CyTexyr::CyTexyr)
if(CyTexyr_TRACE_ENABLED)
    target_link_libraries(app PRIVATE CyInsightLib::CyInsightLib)
endif()
```

Dans une application instrumentée :

```cpp
#include <CyInsightLib/CyInsight.hpp>
// Après la construction des objets de contrôle de l'application :
cyi::Session session;
cyi::Config config;
config.file = "capture.cytrace";
std::string error;
const bool tracing = session.Start(config, error);
// Exécuter le travail CyTexyr même si le suivi est indisponible.
// Fermer les portées et rejoindre les producteurs avant l'arrêt :
if (tracing) session.Stop();
```

Lisez `session.Read()` depuis le thread de contrôle/interface, hors du travail
mesuré. Adaptez `max_threads` et `events_per_thread` à la charge et surveillez
les événements perdus. Utilisez un runtime partagé unique avec des DLL/plugins,
en alignant compilateur, architecture, runtime C++ et configuration. Les exécutables
Windows du build reçoivent une copie de la même DLL. Un runtime installé/récupéré
se trouve sous `bin/` sur Windows ou `lib/` sur Unix ; déployez-le avec l'hôte.
Ne gérez pas les sessions depuis `DllMain` ou un destructeur statique de DLL.

## Mesures disponibles {#events}

Les portées couvrent les E/S d'images, conversions de format/couleur, mipmaps,
assemblage de canaux, cubemaps, encodage de surfaces/images, écriture/lecture
`.cytex`, conteneurs, planification des mips et SVT. Les lots des workers montrent
l'activité parallèle. Les mesures comprennent les octets lus/écrits avec succès,
tâches planifiées, requêtes de mips/tuiles, texels d'entrée, octets préparés et
octets résidents lors de la planification. Les rejets de conteneurs et erreurs
CLI produisent des logs d'erreur.

Seule l'implémentation CyTexyr est instrumentée. Les en-têtes inline publics,
boucles SIMD internes et sources tierces sont inchangés. La durée d'une opération
CyTexyr englobante inclut le temps du codec appelé, sans ajouter d'événements dans
ce codec. Le mode OFF supprime l'instrumentation et l'évaluation de ses arguments ;
recompilez les archives déjà instrumentées pour retirer leur dépendance au runtime.

Consultez le [guide d'intégration CyInsightLib](https://github.com/MrMybal/CyInsightLib/blob/main/docs/Integration.md)
(dépôt privé) pour la configuration globale et l'exploitation des captures.
