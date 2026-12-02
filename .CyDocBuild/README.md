# CyTexyr documentation toolchain

This workspace builds the English and French manual with **CyDoc 0.2.0**.
The source archive in `vendor/` comes from the official CyDoc checkout
([MrMybal/CyDoc](https://github.com/MrMybal/CyDoc)); CyDoc 0.2.0 is not published to npm.
The archive's MIT license and bundled dependency notices remain included.

Requires Node.js 22 or later. From this directory:

```sh
npm ci
npm run build
npm run check
```

Both commands regenerate `../Documentation/`. Edit `manual/en/` first and translate
the corresponding page in `manual/fr/`, keeping IDs, explicit anchors and revisions
aligned. Keep private working notes under `internal/`, outside the manual.

`build.mjs` verifies the installed CyDoc version, runs its CLI, then copies the
application-owned `reader.html` shell. The shell uses the actual CyDoc viewer and
classic local-data bootstrap. Do not edit the generated reader or its bundles.

Open `../Documentation/Documentation.html` directly. Distribute the complete
`Documentation/` directory, including `DocData/` and its notices. The reader needs
neither Node.js nor a web server. CMake installs this export when it is present.

`vendor/cydoc-0.2.0.tgz` pins the generator; `package-lock.json` pins its dependencies.
Never install the unrelated registry package by replacing the local archive dependency.
