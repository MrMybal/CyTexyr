import { spawnSync } from 'node:child_process';
import { copyFile, readFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

const root = new URL('./', import.meta.url);
const packageUrl = new URL('node_modules/cydoc/package.json', root);
const { version } = JSON.parse(await readFile(packageUrl, 'utf8'));
if (version !== '0.2.0') throw new Error(`CyDoc 0.2.0 required; found ${version}`);
const command = process.argv[2] ?? 'build';
if (!['build', 'check'].includes(command)) throw new Error('Expected build or check');
const result = spawnSync(process.execPath, [
  fileURLToPath(new URL('node_modules/cydoc/tools/cli.mjs', root)),
  command,
  'cydoc.config.json'
], { cwd: fileURLToPath(root), stdio: 'inherit' });
if (result.error) throw result.error;
if (result.status !== 0) process.exit(result.status ?? 1);

// App-owned HTML shell; retain CyDoc's classic local-data and reader bootstrap.
await copyFile(new URL('reader.html', root), new URL('../Documentation/Documentation.html', root));
