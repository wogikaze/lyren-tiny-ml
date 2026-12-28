// Bind the typed math declarations to the browser's scalar math functions.
import { readFileSync, writeFileSync } from 'node:fs';
const path = process.argv[2],
  module = JSON.parse(readFileSync(path));
if (module.memory && module.exports.includes('fft')) module.memory = 512;
const { exports: names, functions, ...header } = module;
const host = functions.filter((f) => f.name.startsWith('math_'));
if (host.length) {
  const imports = host.map((f) => ({
    name: f.name,
    from: ['wasm', 'math', f.name.slice(5)],
    args: f.blocks[0].args,
    results: f.results,
    reach: 'args',
  }));
  writeFileSync(
    path,
    JSON.stringify({
      ...header,
      imports,
      exports: names.filter((x) => !x.startsWith('math_')),
      functions: functions.filter((f) => !host.includes(f)),
    }),
  );
}
