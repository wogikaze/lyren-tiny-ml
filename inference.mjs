// Schedule encoder, expansion and decoder passes in Lyren's linear memory.
const f = Math.fround;
const slice = (x) => [x.byteOffset, x.length];
const row = (x, i, d) => x.subarray(i * d, (i + 1) * d);
export function infer(e, r, bytes, { ids, pit }) {
  let ptr = 65536;
  function alloc(n) {
    const a = new Float32Array(e.memory.buffer, ptr, n);
    ptr += 4 * n;
    return a.fill(0);
  }
  let offset = 0;
  function line() {
    const end = bytes.indexOf(10, offset);
    if (end < 0) throw Error('Model header');
    const s = new TextDecoder().decode(bytes.subarray(offset, end));
    offset = end + 1;
    return s.split(' ');
  }
  const [sep, D, eh, dh, el, dl, ek, dk, rank, ch, cn, phases] = line().map(Number);
  const m = {};
  while (offset < bytes.length) {
    const [key, len] = line(),
      n = Number(len);
    m[key] = alloc(n);
    new Uint8Array(e.memory.buffer, m[key].byteOffset, n * 4).set(
      bytes.subarray(offset, offset + 4 * n),
    );
    offset += 4 * n;
  }
  const L = ids.length,
    nl = el + dl,
    gb = alloc(2 * nl * D);
  const dense = (x, w, y, mode = 0) =>
    e.dense(...slice(x), ...slice(w), ...slice(y), mode, 0);
  const dot = (x, w, stride = 1, s = 0) =>
    e.dot(...slice(x), ...slice(w), stride, 0, s);
  for (let i = 0; i < 2 * nl; i++) dense(row(m.gb_u, i, rank), m.gb_v, row(gb, i, D));

  function stack(h, count, H, k, first, loops, dw, w1, w2) {
    const tmp = alloc(count * D),
      c = alloc(D),
      a = alloc(H),
      zero = alloc(0);
    function norm(g = zero, b = zero) {
      for (let t = 0; t < count; t++)
        e.normalize(
          ...slice(row(h, t, D)),
          ...slice(g),
          ...slice(b),
          ...slice(row(tmp, t, D)),
        );
    }
    norm();
    h.set(tmp);
    for (let l = 0; l < loops; l++) {
      norm(row(gb, first + l, D), row(gb, nl + first + l, D));
      for (let t = 0; t < count; t++) {
        e.convolve(...slice(tmp), ...slice(dw), ...slice(c), k, t, 1 << (l % 3), 0);
        dense(c, w1, a, 1);
        dense(a, w2, row(h, t, D), 2);
      }
    }
    norm();
    h.set(tmp);
  }

  const pros = alloc(16 * L),
    x = alloc(40),
    h = alloc(L * D);
  const major = (id) => [2, 5, 6, 7].includes(id);
  let falls = 0,
    begin = 0,
    end = 0,
    seen = false;
  for (let i = 0; i < L; i++) {
    const id = ids[i],
      p = row(pros, i, 16);
    if (id >= 8 && i >= end) {
      begin = end = i;
      seen = false;
      while (ids[end] >= 8) end++;
    }
    e.features(
      ...slice(p),
      pit[i],
      i,
      L,
      i - begin,
      id >= 8 ? end - begin : 0,
      Math.min(4, falls),
      +(seen && pit[i] === 1),
      +ids.includes(6),
    );
    if (pit[i] === 3) seen = true;
    if (i + 1 === end && seen) falls++;
    if (id === 5) falls = Math.max(0, falls - 2);
    p[11] = r.voicing(id);
    p[12] = +(p[11] > 0 && major(ids[i + 1]));
    p[13] = +(i >= L - 3 && !major(id) && id !== 1);
    p[14] = +(major(id) || id === 1);
    p[15] = [
      13, 14, 15, 16, 17, 20, 37, 25, 32, 38, 39, 22, 18, 27, 42, 40, 44, 49,
    ].includes(id)
      ? 1
      : [21, 33, 34].includes(id)
        ? 0.5
        : 0;
    x.set(row(m.art, id, 24));
    x.set(p, 24);
    dense(x, m.in_proj, row(h, i, D));
  }
  if (sep) stack(h, L, eh, ek, 0, el, m.edw, m.ew1, m.ew2);
  else stack(h, L, dh, dk, 0, el, m.dw, m.w1, m.w2);
  const duration = [],
    q = alloc(3 * L);
  let T = 0;
  for (let i = 0; i < L; i++) {
    const id = ids[i],
      v = row(h, i, D),
      p = row(pros, i, 16);
    function logit(j, base) {
      const s = dot(v, m.dur_w.subarray(j), 2, base);
      return dot(p, m.dur_lin.subarray(j), 2, s);
    }
    const d = logit(0, m.bd[id] + m.durb[0]);
    const on = id >= 8 || [1, 2, 4].includes(id) || logit(1, m.durb[1]) > 0;
    duration[i] = on
      ? Math.max(1, Math.round(f(Math.exp(Math.max(0, Math.min(d, 6))) - 1)))
      : 0;
    T += duration[i];
    for (let j = 0; j < 3; j++)
      q[i * 3 + j] = dot(v, m.f0_h.subarray(j), 3, dot(p, m.f0_lin.subarray(j), 3));
  }
  if (!T || T > 5000) throw Error('文章を短くしてください');
  const hd = alloc(T * D),
    position = alloc(4),
    macro = alloc(T + 10),
    index = [];
  for (let i = 0, t = 0; i < L; i++)
    for (let j = 0; j < duration[i]; j++, t++) {
      const n = duration[i],
        a = f((j + 0.5) / n),
        b = f(1 - a);
      position.set([a, b, Math.log(1 + n) * 0.25, Math.min(j, n - 1 - j, 8) * 0.125]);
      for (let d = 0; d < D; d++)
        hd[t * D + d] = dot(position, m.pos.subarray(d), D, h[i * D + d]);
      macro[t + 5] = e.pitch(a, b, ...row(q, i, 3));
      index.push(ids[i]);
    }
  if (sep) stack(hd, T, dh, dk, el, dl, m.ddw, m.dw1, m.dw2);
  else stack(hd, T, dh, dk, el, dl, m.dw, m.w1, m.w2);
  const tau = m.f0_tau.map((v) =>
    Math.min(5, Math.max(0.15, f(Math.log(1 + f(Math.exp(v)))))),
  );
  const kernel = alloc(11);
  let sum = 0;
  for (let i = 0; i < 11; i++) {
    kernel[i] = Math.exp(f(-Math.abs(i - 5) / tau[+(i > 5)]));
    sum = f(sum + kernel[i]);
  }
  for (let i = 0; i < 11; i++) kernel[i] /= sum;
  const f0 = new Float64Array(T);
  for (let t = 0; t < T; t++) {
    const smooth = dot(kernel, macro.subarray(t));
    const log = f(f(smooth + dot(row(hd, t, D), m.f0_d)) + m.bias[0]);
    f0[t] = Math.log(Math.max(50, Math.min(1100, 200 * Math.exp(log))));
  }
  function spectra(width, w, prior, noise, bins) {
    const coeff = alloc(width),
      out = new Float64Array(T * bins);
    ptr = Math.ceil(ptr / 8) * 8;
    const basis = new Float64Array(e.memory.buffer, ptr, bins * width);
    ptr += basis.byteLength;
    const frame = new Float64Array(e.memory.buffer, ptr, bins);
    ptr += frame.byteLength;
    for (let b = 0; b < bins; b++) {
      const angle =
        (Math.log(1 + (12000 * b) / (bins - 1) / 700) / Math.log(1 + 12000 / 700)) *
        Math.PI;
      for (let k = 0; k < width; k++) basis[b * width + k] = Math.cos(k * angle);
    }
    for (let t = 0; t < T; t++) {
      dense(row(hd, t, D), w, coeff);
      for (let k = 0; k < width; k++) {
        const scale = noise
          ? k
            ? f(1.2) / f(1 + f(f(0.28) * k))
            : 2.5
          : k
            ? 1.5 / (1 + 0.25 * k)
            : 3;
        coeff[k] = e.project(
          coeff[k],
          scale,
          m.mcep_mean[noise * ch + k],
          m.alpha_prior[noise],
          prior[index[t] * width + k] ?? 0,
        );
      }
      e.spectrum(...slice(coeff), ...slice(basis), ...slice(frame), 0);
      out.set(frame, t * bins);
    }
    return out;
  }
  return {
    f0,
    harm: spectra(ch, m.out_v, m.prior_h, 0, 257),
    noise: spectra(cn, m.out_n, m.prior_n, 1, 129),
    phase: m.glottal_phase.slice(0, phases),
    start: duration[0],
    end: duration.at(-1),
  };
}
