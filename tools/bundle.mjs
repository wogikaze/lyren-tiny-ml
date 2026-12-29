// Join the modules of a library into the one unit that next_coda reads. A unit has at
// most 131,071 bytes, so comments and declarations that nothing names are left
// out. A local with the name of a declaration keeps it, which can only keep too much.
//   node tools/bundle.mjs root.lyr module.lyr... > unit
import { readFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

// Names in a text, and those behind a point also with the name in front of it. The holes
// of a string hold code.
function words(text) {
  const found = [];
  for (const [word] of text.matchAll(/[A-Za-z_][A-Za-z0-9_]*(?:\.[A-Za-z_][A-Za-z0-9_]*)*/g)) {
    const parts = word.split('.');
    found.push(...parts, ...parts.slice(1).map((n, i) => parts[i] + '.' + n));
  }
  return found;
}

// A list of imports, as `let env.core.(arith.(bits), num.(u32))`, is one import for each
// of its items.
function items(part) {
  const list = /^let ((?:\{pub\} )?env[\w.]*)\.\(([\s\S]*)\)$/.exec(part.join('\n'));
  if (!list || !/[.(]/.test(list[2])) return [part];
  const found = [''];
  let depth = 0;
  for (const c of list[2]) {
    depth += (c === '(') - (c === ')');
    if (c === ',' && !depth) found.push('');
    else found[found.length - 1] += c;
  }
  return found
    .map((item) => item.replace(/\s+/g, ' ').trim())
    .filter(Boolean)
    .map((item) => [`let ${list[1]}.${item}`]);
}

function declarations(path) {
  const lines = readFileSync(path, 'utf8').split('\n').filter((line) => !/^\s*(\/\/.*)?$/.test(line));
  const found = [];
  for (const line of lines) {
    if (line.startsWith('let ')) found.push([]);
    found.at(-1).push(line);
  }
  return found.flatMap(items).map((part) => {
    const text = part.join('\n');
    const imported = /^let (?:\{pub\} )?(env[\w.]*?)(?:\.\(([^)]*)\))?$/.exec(text);
    if (text.startsWith('let env.module')) return { kind: 'name', text };
    if (imported) return { kind: 'import', text, from: imported[1], names: imported[2]?.split(',').map((x) => x.trim()).filter(Boolean) };
    const head = /^let (?:\{[^}]*\} )?([^\s:]+)([\s\S]*?):=/.exec(text);
    const names = [head[1]];
    // The cases of a sum are names of the module too.
    if (!head[2].includes(':')) for (const line of part.slice(1)) { const m = /^  \| (\w+)/.exec(line); if (m) names.push(m[1]); }
    return { kind: 'value', text, names, exported: /^let \{pub\}/.test(text), uses: words(text) };
  });
}

export function bundle(root, modules) {
  const files = [...modules, root].map((path) => {
    const parts = declarations(path);
    const values = new Map();
    for (const d of parts) for (const n of d.names && d.kind === 'value' ? d.names : []) values.set(n, d);
    const module = parts.find((d) => d.kind === 'name')?.text.split(':= ')[1];
    return { parts, values, module };
  });
  const byModule = new Map(files.map((file) => [file.module, file]));
  for (const file of files) {
    file.scope = new Map(file.values);
    for (const { kind, from, names } of file.parts) {
      const source = kind === 'import' && byModule.get(from);
      if (!source) continue;
      const alias = from.split('.').at(-1);
      if (names) for (const n of names) file.scope.set(n, source.values.get(n));
      else for (const [n, d] of source.values) file.scope.set(alias + '.' + n, d);
    }
  }
  const kept = new Set(), queue = [];
  const reach = (file, d) => queue.push([file, d]);
  for (const d of files.at(-1).parts) if (d.exported) reach(files.at(-1), d);
  const home = new Map(files.flatMap((file) => file.parts.map((d) => [d, file])));
  while (queue.length) {
    const [file, d] = queue.pop();
    if (kept.has(d)) continue;
    kept.add(d);
    for (const word of d.uses) {
      const next = file.scope.get(word);
      if (next) reach(home.get(next), next);
    }
  }
  return files.map((file) => {
    const own = file.parts.filter((d) => kept.has(d));
    if (!own.length) return '';
    const used = new Set(own.flatMap((d) => d.uses).flatMap((w) => [w, w.split('.')[0]]));
    return file.parts.flatMap((d) => {
      if (d.kind === 'value') return kept.has(d) ? [d.text] : [];
      if (d.kind === 'name') return [d.text];
      const source = byModule.get(d.from);
      if (source && !source.parts.some((x) => kept.has(x))) return [];
      if (!d.names) return used.has(d.from.split('.').at(-1)) ? [d.text] : [];
      const left = d.names.filter((n) => used.has(n) && (!source || kept.has(source.values.get(n))));
      return left.length ? [d.text.replace(/\([^)]*\)$/, `(${left.join(', ')})`)] : [];
    }).join('\n') + '\n';
  }).join('');
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) process.stdout.write(bundle(process.argv[2], process.argv.slice(3)));
