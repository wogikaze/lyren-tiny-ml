// Give a module of next_coda its memory. A library ends its heap at a constant, four
// pages behind its static data, and asks for no more than that. Move the end up to
// pages less window. The window behind it belongs to the host.
//   node link.mjs module.json pages window
import { readFileSync, writeFileSync } from 'node:fs';
const [path, pages, window] = process.argv.slice(2);
const module = JSON.parse(readFileSync(path));
const end = module.memory * 65536;
let moved = 0;
for (const { blocks } of module.functions)
  for (const { body } of blocks)
    for (const step of body)
      if (step[0] === 'const' && +step.at(-1) === end) {
        step[step.length - 1] = (pages - window) * 65536;
        moved++;
      }
if (!moved) throw Error('no end of a heap in ' + path);
module.memory = +pages;
writeFileSync(path, JSON.stringify(module));
