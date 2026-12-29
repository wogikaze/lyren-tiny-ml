// Give a module of next_coda its memory. A library asks for the pages that it needs
// itself, and its allocator ends the heap at the end of them. Move the end up to
// pages less window. The window behind it belongs to the host.
//   node tools/link.mjs module.coda pages window
import { readFileSync, writeFileSync } from 'node:fs';
const [path, pages, window] = process.argv.slice(2);
const lines = readFileSync(path, 'utf8').split('\n');
const memory = lines.findIndex((line) => /^  memory \d+$/.test(line));
if (memory < 0) throw Error('no memory in ' + path);
const end = new RegExp(`\\b${lines[memory].split(' ').at(-1) * 65536}:i32\\b`, 'g');
const to = `${(pages - window) * 65536}:i32`;
// Other functions may hold the same number, as the slots of an arena.
const from = lines.findIndex((line) => line.startsWith('  @rt_req_alloc('));
const stop = lines.indexOf('  }', from);
let moved = 0;
for (let i = from; 0 <= from && i < stop; i++)
  lines[i] = lines[i].replace(end, () => (moved++, to));
if (!moved) throw Error('no end of a heap in ' + path);
lines[memory] = `  memory ${pages}`;
writeFileSync(path, lines.join('\n'));
