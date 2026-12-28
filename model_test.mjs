import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import assert from 'node:assert/strict';
import { decodeModel } from './models.mjs';

// Derived from the four upstream loaders at the revision in README.md.
const expected = {
  'awa-voice-2kb.k2fn': '5c1ba35eee53a61d98b6a635adf399b3395557039cde991c219ef4030ada3328',
  'awa-voice-754b.a5v2': 'e9bfd94789dd0d889d5ce8f4794dafc2c3f90a9243e73c5f8187bb835b369a5a',
  'awa-g2p-5kb.ag2u': 'd191f4222fccca9c67df805d205b214e6c87c0bddc9dc9c87ddcc5ef80f6cdfc',
  'awa-g2p.ag2u': 'bb2e024855c3ceb23b2d94158cd911b968ac3756100b685aff7c3ba4b6c41448',
};
const math = Object.assign(Object.create(Math), {
  cast: Number, real: Number, expf: Math.exp, root: Math.sqrt, narrow: Math.fround,
});
async function load(name) {
  const { instance } = await WebAssembly.instantiate(readFileSync(name), { math });
  return instance.exports;
}
const codec = await load('codec.wasm');
const prior = await load('prior.wasm');
for (const [name, digest] of Object.entries(expected)) {
  const bytes = readFileSync('models/' + name);
  const m = await decodeModel(codec, prior, name, bytes);
  const hash = createHash('sha256');
  if (m.tensors) {
    for (const key of Object.keys(m.tensors).sort()) hash.update(m.tensors[key]);
  } else {
    hash.update(JSON.stringify([[...m.dict], [...m.two], [...m.many], [...m.accents]]));
  }
  assert.equal(hash.digest('hex'), digest, name);
}
