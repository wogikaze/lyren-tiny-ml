import './model_test.mjs';
import { readFileSync as read } from 'node:fs';
import assert from 'node:assert/strict';
import { gunzipSync } from 'node:zlib';
import { classifier, speech } from './engines.mjs';

const source = read('models/model.py');
assert.deepEqual(gunzipSync(read('models/model.py.gz')), source);
const digit = (await WebAssembly.instantiate(read('digit.wasm'))).instance.exports;
const predict = classifier(digit, source);
const image = new Uint8Array(784);
for (let y = 4; y < 24; y++) image.fill(255, y * 28 + 12, y * 28 + 16);
const scores = predict(image);
assert.equal(scores.indexOf(Math.max(...scores)), 1);
if (process.argv[2]) {
  const samples = gunzipSync(read(process.argv[2]));
  for (const [i, label] of [7, 2, 1, 0, 4, 1, 4, 9, 5, 9].entries()) {
    const scores = predict(samples.subarray(16 + i * 784, 16 + (i + 1) * 784));
    assert.equal(scores.indexOf(Math.max(...scores)), label);
  }
}
const requests = new Set();
const say = await speech((path) => {
  requests.add(path);
  return read(path);
});
await assert.rejects(say('  '));
for (const [voice, n] of [
  ['awa-voice-2kb.k2fn', 41472],
  ['awa-voice-754b.a5v2', 39936],
]) {
  const { kana, pcm } = await say('今日はいい天気ですね。', voice, 'awa-g2p-5kb.ag2u');
  assert.equal(kana, 'キョーワイイテンキデスネ');
  assert.equal(pcm.length, n);
  assert.ok(pcm.every((x) => Number.isFinite(x) && Math.abs(x) <= 1));
  assert.ok(pcm.some((x) => Math.abs(x) > 0.1));
}

for (const name of ['digit', 'voice', 'reading', 'codec', 'prior']) {
  const module = new WebAssembly.Module(read(name + '.wasm'));
  for (const imp of WebAssembly.Module.imports(module)) {
    assert.equal(imp.kind, 'function');
    assert.equal(imp.module, 'math');
    assert.ok(
      [
        'round',
        'narrow',
        'sin',
        'cos',
        'exp',
        'floor',
        'sqrt',
        'log',
        'cast',
        'real',
        'double',
        'widen',
        'root',
        'expf',
      ].includes(imp.name),
    );
  }
}
await assert.rejects(say('あ'.repeat(81)));
await assert.rejects(say('###', 'awa-voice-2kb.k2fn', ''));
import { createHash } from 'node:crypto';
for (const [i, [text, reading, n, hash]] of JSON.parse(
  read('reference.json'),
).entries()) {
  const voice = i % 2 ? 'awa-voice-754b.a5v2' : 'awa-voice-2kb.k2fn';
  const g = i === 2 ? '' : i % 2 ? 'awa-g2p.ag2u' : 'awa-g2p-5kb.ag2u';
  const { kana, pcm } = await say(text, voice, g);
  assert.equal(kana, reading);
  assert.equal(pcm.length, n);
  assert.equal(createHash('sha256').update(pcm).digest('hex'), hash);
}
const files = [
  'awa-g2p-5kb.ag2u',
  'awa-g2p.ag2u',
  'awa-voice-754b.a5v2',
  'awa-voice-2kb.k2fn',
];
assert.deepEqual(
  [...requests].filter((x) => x.startsWith('models/')).sort(),
  files.map((x) => 'models/' + x).sort(),
);
const bad = await speech((path) =>
  path.startsWith('models/') ? read(path).subarray(1) : read(path),
);
await assert.rejects(bad('テスト', files[2], ''), /モデル/);
await assert.rejects(bad('日本', files[3], files[0]), /モデル/);
console.log('Passed');
