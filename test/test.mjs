import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';
import { gunzipSync } from 'node:zlib';
import { classifier, speech } from '../web/engines.mjs';

// A path from the root of the repository, so the test runs from any directory.
const root = new URL('../', import.meta.url);
const read = (path) => readFileSync(new URL(path, root));
const source = read('models/model.py');
assert.deepEqual(gunzipSync(read('models/model.py.gz')), source);
const digit = (await WebAssembly.instantiate(read('wasm/digit.wasm'))).instance.exports;
const predict = classifier(digit, source);
const image = new Uint8Array(784);
for (let y = 4; y < 24; y++) image.fill(255, y * 28 + 12, y * 28 + 16);
const scores = predict(image);
assert.equal(scores.indexOf(Math.max(...scores)), 1);
if (process.argv[2]) {
  const samples = gunzipSync(readFileSync(process.argv[2]));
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

// One call takes a whole input, and no module calls back into JavaScript.
for (const [name, call] of [
  ['digit', 'classify'],
  ['reading', 'read'],
  ['voice', 'speak'],
]) {
  const module = new WebAssembly.Module(read('wasm/' + name + '.wasm'));
  assert.deepEqual(WebAssembly.Module.imports(module), []);
  const functions = WebAssembly.Module.exports(module).filter((x) => x.kind === 'function');
  assert.deepEqual(functions.map((x) => x.name), [call]);
}
await assert.rejects(say('あ'.repeat(81)));
await assert.rejects(say('###', 'awa-voice-2kb.k2fn', ''));
import { createHash } from 'node:crypto';
for (const [i, [text, reading, n, hash]] of JSON.parse(
  read('test/reference.json'),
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
// The worker of the page, with the files of the repository for what it fetches.
const answers = [];
Object.assign(globalThis, {
  onmessage: null,
  fetch: async (name) => new Response(read(name)),
  postMessage: (message) => answers.push(message),
});
await import('../web/worker.mjs');
const ask = (data) => globalThis.onmessage({ data });
const phrase = { voice: files[3], reading: files[0] };
await ask({ warm: true });
await ask({ id: 7, pixels: image });
await ask({ key: 'a', text: '今日はいい天気ですね。', ...phrase });
await ask({ key: 'b', text: '  ', ...phrase });
assert.equal(answers.length, 3);
assert.deepEqual([answers[0].id, answers[0].answer], [7, 1]);
assert.deepEqual([answers[1].key, answers[1].kana], ['a', 'キョーワイイテンキデスネ']);
assert.equal(answers[1].pcm.length, 41472);
assert.ok(answers[0].ms >= 0 && answers[1].ms >= 0);
assert.deepEqual(Object.keys(answers[2]).sort(), ['error', 'id', 'key']);
assert.equal(answers[2].key, 'b');
console.log('Passed');
