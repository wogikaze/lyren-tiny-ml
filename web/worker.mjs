import { classifier, speech } from './engines.mjs';
// A name is a path from the root of the repository, which is the root of the page.
const root = new URL('../', import.meta.url);
const cache = new Map();
function load(name) {
  if (!cache.has(name))
    cache.set(
      name,
      fetch(new URL(name, root)).then(async (r) => {
        if (!r.ok) throw Error(name + ' ' + r.status);
        return new Uint8Array(await r.arrayBuffer());
      }),
    );
  return cache.get(name);
}
let run, talk;
const digits = () =>
  (run ??= (async () =>
    classifier(
      (await WebAssembly.instantiate(await load('wasm/digit.wasm'))).instance.exports,
      await load('models/model.py'),
    ))());
// A browser compiles a function well only after it has run for a while. Run the
// classifier on a stroke before the first digit comes, so that one is as quick as the rest.
async function warm() {
  const judge = await digits();
  const stroke = new Uint8Array(784);
  for (let y = 4; y < 24; y++) stroke.fill(255, y * 28 + 12, y * 28 + 16);
  for (let i = 0; i < 12; i++) judge(stroke);
}
onmessage = async ({ data: d }) => {
  try {
    if (d.warm) {
      await warm();
    } else if (d.pixels) {
      const judge = await digits();
      const start = performance.now();
      const scores = judge(d.pixels);
      postMessage({
        id: d.id,
        answer: scores.indexOf(Math.max(...scores)),
        ms: performance.now() - start,
      });
    } else {
      talk ??= speech(load);
      const said = await (await talk)(d.text, d.voice, d.reading);
      postMessage({ key: d.key, ...said }, [said.pcm.buffer]);
    }
  } catch (error) {
    postMessage({ id: d.id, key: d.key, error: error.message });
  }
};
