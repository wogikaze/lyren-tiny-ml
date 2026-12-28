import { classifier, speech } from './engines.mjs';
const cache = new Map();
function load(name) {
  if (!cache.has(name))
    cache.set(
      name,
      fetch(name).then(async (r) => {
        if (!r.ok) throw Error(name + ' ' + r.status);
        return new Uint8Array(await r.arrayBuffer());
      }),
    );
  return cache.get(name);
}
let run, talk;
onmessage = async ({ data: d }) => {
  try {
    const start = performance.now();
    if (d.pixels) {
      run ??= classifier(
        (await WebAssembly.instantiate(await load('digit.wasm'))).instance.exports,
        await load('models/model.py'),
      );
      const scores = run(d.pixels);
      postMessage({
        id: d.id,
        answer: scores.indexOf(Math.max(...scores)),
        ms: performance.now() - start,
      });
    } else {
      talk ??= await speech(load);
      postMessage(await talk(d.text, d.voice, d.reading));
    }
  } catch (error) {
    postMessage({ id: d.id, error: error.message });
  }
};
