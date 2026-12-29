import { statSync, writeFileSync, readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
process.chdir(fileURLToPath(new URL('../', import.meta.url)));
const size = (file) => statSync(file).size;
const sizes = { originalCpp: 64104 + 42711 + 4478, originalWasm: 35053 + 16907 };
for (const file of [
  ...readdirSync('wasm').map((x) => 'wasm/' + x),
  ...readdirSync('src').map((x) => 'src/' + x),
  'web/engines.mjs',
  ...readdirSync('models').map((x) => 'models/' + x),
])
  sizes[file] = size(file);
writeFileSync('web/sizes.json', JSON.stringify(sizes, null, 2) + '\n');
