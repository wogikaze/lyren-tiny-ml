import { statSync, writeFileSync, readdirSync } from 'node:fs';
const sizes = { originalCpp: 64104 + 42711 + 4478, originalWasm: 35053 + 16907 };
for (const file of [
  ...readdirSync('.').filter((x) => /\.(lyr|wasm)$/.test(x)),
  'engines.mjs',
  'frontend.mjs',
  'models.mjs',
  'inference.mjs',
  'vocoder.mjs',
  ...readdirSync('models').map((x) => 'models/' + x),
])
  sizes[file] = statSync(file).size;
writeFileSync('sizes.json', JSON.stringify(sizes, null, 2) + '\n');
