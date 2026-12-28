// The codec arena is reused after each decode. Only copied tensors and
// JavaScript dictionary entries escape. Check the four supported inputs
// before using their variable-length table headers.
const files = {
  'awa-g2p-5kb.ag2u':
    '778e5eb62cddd4be855b6207b2378e34803b0d54130a5158fb36afdfa4a5a92d',
  'awa-g2p.ag2u': 'a2ed297e4d302630a76875b77b0a49ba30b3b3560d61085a2fd6b9101185f1e9',
  'awa-voice-2kb.k2fn':
    '36847784fa9183f8fb38e3cf5fda0302f842e12db89fa5a9e01a3e89a3bb0bc0',
  'awa-voice-754b.a5v2':
    '8f57e53ce6f5be808f3307af4568244dc4b82242ef34392dc874b5c4a19facb7',
};
const view = (x) => [x.byteOffset, x.length];
export async function decodeModel(codec, prior, name, data) {
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
  if (
    Array.from(digest, (b) => b.toString(16).padStart(2, '0')).join('') !== files[name]
  )
    throw Error('モデルのデータが一致しません');
  let ptr = 65536;
  function alloc(n, type = Uint32Array) {
    const buffer = new type(codec.memory.buffer, ptr, n);
    ptr += 4 * n;
    return buffer;
  }
  const raw = alloc(data.length);
  raw.set(data);
  function distribution(weights, n, mode = 0) {
    const cdf = alloc(n + 1);
    codec.cdf(...view(weights), mode, ...view(cdf));
    if (cdf[n] !== 16384 || cdf.some((v, i) => i && v <= cdf[i - 1]))
      throw Error('Invalid CDF');
    return cdf;
  }
  function stream(input) {
    let state = [30, 0, 1073741823, codec.begin(...view(input))];
    return (cdf, n) => {
      const symbols = alloc(n);
      state = codec.decode(...view(input), ...view(cdf), ...view(symbols), ...state, 0);
      return symbols;
    };
  }
  const context = { raw, codec, alloc, distribution, stream };
  return name.endsWith('.ag2u') ? dictionary(context) : voice(context, prior);
}

function dictionary({ raw, codec, alloc, distribution, stream }) {
  const word = (i) => raw[i] + 256 * raw[i + 1];
  const tiers = [word(6), word(8), word(10), word(12)];
  const sizes = [word(18), word(20), word(22)];
  sizes.push(word(16) - sizes[0] - sizes[1] - sizes[2]);
  const packed = raw.subarray(146, 146 + word(30));
  let pos = 0;
  function keys(n, k, base = 0) {
    const x = alloc(n);
    pos = codec.rice(...view(packed), ...view(x), pos, k, base, 0);
    return x;
  }
  function overrides(n, k, width) {
    const ids = keys(n, k),
      values = alloc(n);
    pos = codec.fixed(...view(packed), ...view(values), pos, width, 0);
    return new Map(Array.from(ids, (id, i) => [id, values[i]]));
  }
  const chars = keys(word(4), raw[34], 0x4e00);
  const two = new Set(keys(word(24), raw[35]));
  const many = overrides(word(26), raw[36], 2);
  const accents = overrides(word(28), raw[37], 3);
  const read = stream(raw.subarray(146 + packed.length));
  const group = (i, n, size) => read(distribution(raw.subarray(i, i + n), n), size);
  const prefixes = group(
    38,
    8,
    tiers.reduce((a, b) => a + b),
  );
  const suffixes = group(46, 92, word(14));
  const counts = group(138, 4, chars.length);
  const tags = group(142, 4, word(16)),
    ids = alloc(tags.length);
  const readings = [];
  let si = 0;
  for (const [t, n] of tiers.entries()) {
    const indices = read(distribution(raw.subarray(0, 0), n, 2), sizes[t]);
    const used = codec.scatter(
      ...view(tags),
      ...view(indices),
      ...view(ids),
      t,
      readings.length,
      0,
      0,
    );
    if (used !== indices.length) throw Error('Invalid reading tier');
    let prev = alloc(0);
    for (let j = 0; j < n; j++) {
      const output = alloc(32);
      const [next, count] = codec.reading(
        ...view(prev),
        ...view(suffixes),
        ...view(output),
        prefixes[readings.length],
        si,
        0,
      );
      si = next;
      prev = output.subarray(0, count);
      readings.push(String.fromCodePoint(...prev));
    }
  }
  const dict = new Map();
  let start = 0;
  for (const [i, ch] of chars.entries()) {
    const end = start + counts[i] + 1;
    dict.set(
      ch,
      Array.from(ids.subarray(start, end), (id) => readings[id]),
    );
    start = end;
  }
  if (start !== ids.length) throw Error('Invalid reading count');
  return { dict, two, many, accents };
}

// Tensor order and channel scale axes for the A5V2 and K2FN architectures.
// Each entry specifies name, element count, scale count and scale stride.
const compact = [
  ['ac', 32],
  ['base', 36],
  ['f0_lin', 48],
  ['dur_lin', 32],
  ['dw', 112],
  ['gb_u', 96],
  ['gb_v', 64],
  ['pos', 64],
  ['dur_w', 32],
  ['f0_h', 48],
  ['f0_d', 16],
  ['art_proj', 384],
  ['pros_u', 64],
  ['pros_v', 64],
  ['w1', 448],
  ['w2', 448],
  ['out_v', 320, 20],
  ['out_n', 192],
];
const standard = [
  ['base', 36],
  ['in_proj', 880, 22],
  ['edw', 110, 22, 5],
  ['ew1', 616],
  ['ew2', 616, 22],
  ['ddw', 154, 22, 7],
  ['dw1', 1056],
  ['dw2', 1056, 22],
  ['gb_u', 144],
  ['gb_v', 132],
  ['pos', 88],
  ['out_v', 528, 24],
  ['out_n', 264, 12],
  ['dur_w', 44, 2],
  ['f0_h', 66, 3],
  ['f0_d', 22],
];

function voice({ raw, codec, alloc, distribution, stream }, prior) {
  const small = raw[0] === 65;
  const config = small
    ? [0, 16, 28, 28, 4, 8, 7, 7, 4, 20, 12, 12]
    : [1, 22, 28, 48, 4, 8, 5, 7, 6, 24, 12, 16];
  let offset = 5;
  const floats = (n) => alloc(n, Float32Array);
  function take(n) {
    const x = raw.subarray(offset, offset + n);
    offset += n;
    return x;
  }
  function word() {
    const [a, b] = take(2);
    return a + 256 * b;
  }
  function half() {
    return codec.half(word());
  }
  function unpack(n, scale, mode = 0) {
    const values = floats(n);
    codec.unpack(
      ...view(take(mode === 2 ? n / 2 : n)),
      ...view(values),
      scale,
      mode,
      0,
    );
    return values;
  }
  const m = { durb: Float32Array.of(half(), half()), bias: Float32Array.of(half()) };
  const dc = small ? [half(), half()] : [];
  m.f0_tau = unpack(2, 4 / 127);
  if (small) {
    m.alpha_prior = unpack(2, 1.5 / 127);
    m.glottal_phase = unpack(12, half(), 2);
  } else {
    m.alpha_prior = new Float32Array(2);
    m.mcep_mean = unpack(36, half());
    m.glottal_phase = unpack(16, half());
    m.f0_lin = unpack(48, half());
    m.dur_lin = unpack(32, half());
  }
  const layout = small ? compact : standard;
  const scales = layout.map(([, , count = 1]) => unpack(count, 1, 1));
  const first = distribution(take(2), 31, 1);
  const second = small ? distribution(take(2), 31, 1) : null;
  let read = stream(take(small ? word() : raw.length - offset));
  for (const [i, [key, n, , stride = 1]] of layout.entries()) {
    if (small && i === 11) read = stream(raw.subarray(offset));
    const symbols = read(small && i >= 11 ? second : first, n);
    m[key] = floats(n);
    codec.tensor(...view(symbols), ...view(scales[i]), ...view(m[key]), stride, 0);
  }
  if (small) {
    m.in_proj = floats(640);
    m.in_proj.set(m.art_proj);
    codec.fold(
      ...view(m.pros_u),
      ...view(m.pros_v),
      ...view(m.in_proj.subarray(384)),
      0,
    );
    m.mcep_mean = m.ac.map((v, i) => codec.mean(i, v, ...dc));
    for (const k of ['art_proj', 'pros_u', 'pros_v', 'ac']) delete m[k];
  }
  for (const k in m) m[k] = m[k].slice();
  generate(prior, m, small);
  return { config, tensors: m };
}

function generate(e, m, small) {
  let ptr = 65536;
  function alloc(n, type = Float64Array) {
    const x = new type(e.memory.buffer, ptr, n);
    ptr += x.byteLength;
    return x;
  }
  const base = alloc(36, Float32Array),
    bd = alloc(56, Float32Array),
    art = alloc(56 * 24, Float32Array);
  base.set(m.base);
  e.durations(...view(base), ...view(bd), 0);
  delete m.base;
  for (let id = 0; id < 56; id++)
    e.articulation(...view(art.subarray(id * 24, id * 24 + 24)), id, 0, 0);
  m.bd = bd.slice();
  m.art = art.slice();
  function band(noise, k, width) {
    if (!small) return new Float32Array();
    const b = alloc(k * width),
      a = alloc(2 * k * k),
      p = alloc(k * width);
    const x = alloc(56 * width),
      y = alloc(56 * k, Float32Array);
    e.basis(...view(b), width, 0);
    e.gram(...view(b), ...view(a), width, k, 0);
    e.inverse(...view(a), k, 0);
    e.projection(...view(a), ...view(b), ...view(p), k, width, 0);
    e.spectra(...view(x), noise, width, 0);
    for (let j = 0; j < k; j++)
      e.column(...view(x), ...view(p), ...view(y), k, width, j, 0, 0);
    return y.slice();
  }
  m.prior_h = band(0, 20, 64);
  m.prior_n = band(1, 12, 32);
}
