import { statSync, writeFileSync, readdirSync } from 'node:fs';
const size = (file) => statSync(file).size;
const sizes = { originalCpp: 64104 + 42711 + 4478, originalWasm: 35053 + 16907 };
for (const file of [
  ...readdirSync('.').filter((x) => x.endsWith('.wasm')),
  ...readdirSync('src').map((x) => 'src/' + x),
  'engines.mjs',
  ...readdirSync('models').map((x) => 'models/' + x),
])
  sizes[file] = size(file);
writeFileSync('sizes.json', JSON.stringify(sizes, null, 2) + '\n');
