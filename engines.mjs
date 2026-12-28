export function classifier(e, source) {
  const m = new Float32Array(e.memory.buffer);
  const w = m.subarray(1024, 2010);
  const scales = [32.493, 0.079368, 1, 1, 0.15962, 0.0407925, 0.62967];
  let start = 0;
  for (const [i, end] of [10, 226, 706, 778, 786, 978, 986].entries()) {
    for (; start < end; start++)
      w[start] = (source[start + 4] - 71) * Math.fround(scales[i]);
  }
  const k = m.subarray(2048, 2624);
  for (let i = 0; i < 576; i++)
    k[i] = e.kernel(
      w.byteOffset,
      986,
      786 + 3 * Math.floor(i / 9),
      10 + (i % 9) + 27 * Math.floor(i / 72),
    );
  const a = m.subarray(3000, 10200),
    b = m.subarray(11000, 18200);
  const features = m.subarray(19000, 19048);

  function conv(x, y, n, first = false) {
    y.fill(0);
    const count = first ? 1 : 8;
    const filter = first ? w.byteOffset + 706 * 4 : k.byteOffset;
    e.layer(
      x.byteOffset,
      x.length,
      y.byteOffset,
      y.length,
      filter,
      count * 72,
      w.byteOffset + 4 * (first ? 778 : 978),
      8,
      n,
      count,
      0,
      0,
      0,
    );
  }
  return (pixels) => {
    const scores = new Float32Array(10);
    for (let dy = -2; dy <= 2; dy++)
      for (let dx = -2; dx <= 2; dx++) {
        a.fill(0);
        for (let y = 0; y < 28; y++)
          for (let x = 0; x < 28; x++)
            a[(y + 1) * 30 + x + 1] =
              pixels[((y + 28 - dy) % 28) * 28 + ((x + 28 - dx) % 28)] / 255;
        conv(a, b, 30, true);
        for (const n of [30, 16]) {
          conv(b, a, n);
          conv(a, b, n);
          const s = n / 2 + 1;
          a.fill(0);
          for (let c = 0; c < 8; c++)
            for (let y = 0; y < s - 2; y++)
              for (let x = 0; x < s - 2; x++)
                a[c * s * s + (y + 1) * s + x + 1] = e.pool(
                  b.byteOffset,
                  b.length,
                  c * n * n + (2 * y + 1) * n + 2 * x + 1,
                  n,
                );
          b.set(a);
        }
        for (let i = 0; i < 48; i++)
          features[i] = e.average(
            b.byteOffset,
            b.length,
            Math.floor(i / 6) * 81 + 10 + Math.floor((i % 6) / 2) * 18 + (i % 2) * 3,
          );
        for (let i = 0; i < 10; i++)
          scores[i] += e.linear(
            features.byteOffset,
            48,
            w.byteOffset,
            986,
            226 + 48 * i,
            0,
            w[i],
          );
      }
    return Array.from(scores);
  };
}

import { lexicon, convert, phones } from './frontend.mjs';
import { infer } from './inference.mjs';
import { vocode } from './vocoder.mjs';

export async function speech(load) {
  const math = Object.assign(Object.create(Math), {
    widen: Number,
    double: Number,
    cast: Number,
    real: Number,
    root: Math.sqrt,
    expf: Math.exp,
  });
  async function module(name) {
    return (await WebAssembly.instantiate(await load(name + '.wasm'), { math }))
      .instance.exports;
  }
  const [e, r] = await Promise.all([module('voice'), module('reading')]);
  const models = new Map();
  async function model(name) {
    if (!models.has(name)) {
      const data = await load('models/' + name + '.gz');
      const stream = new Blob([data])
        .stream()
        .pipeThrough(new DecompressionStream('gzip'));
      const bytes = new Uint8Array(await new Response(stream).arrayBuffer());
      models.set(name, name.endsWith('.ag2u') ? lexicon(bytes) : bytes);
    }
    return models.get(name);
  }
  return async (text, voice, reading) => {
    if (!text.trim() || [...text].length > 80 || text.includes('\0'))
      throw Error('1〜80文字で入力してください');
    const kana = (reading && convert(r, await model(reading), text)) || text;
    const input = phones(r, kana);
    const frames = infer(e, r, await model(voice), input);
    return { kana, pcm: vocode(e, frames) };
  };
}
