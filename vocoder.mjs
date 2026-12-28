// Each band uses a quarter-window hop. Reuse the acoustic scratch arena.
export function vocode(e, { f0, harm, noise, phase, start, end }) {
  const len = f0.length * 256;
  const output = new Float64Array(len);
  let next = 65536;
  function alloc(n) {
    const a = new Float64Array(e.memory.buffer, next, n);
    next += 8 * n;
    return a;
  }
  const src = alloc(len + 1024),
    acc = alloc(len + 1024),
    gain = alloc(len + 1024);
  const scratch = next;
  function shape(n, spec, harmonic) {
    next = scratch;
    const h = n / 2,
      hop = n / 4,
      bins = h + 1;
    const r = alloc(n),
      im = alloc(n),
      a = alloc(n),
      b = alloc(n),
      w = alloc(n);
    const dispersion = alloc(harmonic ? phase.length : 0);
    if (harmonic) dispersion.set(phase);
    const fft = (x, y, sign) => e.fft(x.byteOffset, n, y.byteOffset, n, sign);
    for (let i = 0; i < n; i++) w[i] = 0.5 - 0.5 * Math.cos((2 * Math.PI * i) / n);
    src.fill(0);
    acc.fill(0);
    gain.fill(0);
    if (harmonic) {
      let p = 0;
      for (let t = 0; t < f0.length; t++)
        p = e.excitation(
          src.byteOffset + 8 * (h + 256 * t),
          256,
          f0[t],
          f0[t + 1] ?? f0[t],
          p,
          0,
        );
    } else e.noise(src.byteOffset + h * 8, len, 0, 0);
    for (let j = 0; j < len / hop + 3; j++) {
      const offset = j * hop;
      const left = Math.min(f0.length - 1, Math.floor(offset / 256)) * bins;
      const right = Math.min(f0.length - 1, Math.ceil(offset / 256)) * bins;
      for (let i = 0; i <= h; i++) {
        const v = harmonic ? 0.5 * (spec[left + i] + spec[right + i]) : spec[left + i];
        a[i] = Math.max(-14, Math.min(6, v));
        if (i > 0) a[n - i] = a[i];
      }
      b.fill(0);
      e.cepstrum(
        a.byteOffset,
        n,
        b.byteOffset,
        n,
        dispersion.byteOffset,
        dispersion.length,
      );
      e.window(src.byteOffset + 8 * offset, n, w.byteOffset, n, r.byteOffset, n, 0);
      im.fill(0);
      fft(r, im, -1);
      b.fill(0);
      fft(a, b, -1);
      e.filter(
        r.byteOffset,
        bins,
        im.byteOffset,
        bins,
        a.byteOffset,
        bins,
        b.byteOffset,
        bins,
        0,
      );
      im[0] = im[h] = 0;
      for (let i = 1; i < h; i++) {
        r[n - i] = r[i];
        im[n - i] = -im[i];
      }
      fft(r, im, 1);
      e.overlap(
        acc.byteOffset + 8 * offset,
        n,
        gain.byteOffset + 8 * offset,
        n,
        r.byteOffset,
        n,
        w.byteOffset,
        n,
        1 / n,
        0,
      );
    }
    for (let i = 0; i < len; i++)
      output[i] += acc[h + i] / Math.max(gain[h + i], 1e-12);
  }
  shape(512, harm, true);
  shape(256, noise, false);
  const a = Math.max(1, start * 64),
    b = Math.max(1, end * 64);
  for (let i = 0; i < len; i++)
    src[i] = e.fade(output[i], (i - a) / a, (len - b - i) / b);
  const levels = [];
  for (let i = 0; i + 480 <= len; i += 480)
    levels.push(
      10 * Math.log10(e.energy(src.byteOffset + 8 * i, 480, 0, 0) / 480 + 1e-10),
    );
  const cutoff = Math.max(...levels) - 25;
  const active = levels.filter((x) => x > cutoff);
  const mean = active.length ? active.reduce((a, b) => a + b, 0) / active.length : -100;
  const g = Math.max(0.5, Math.min(2.5, 10 ** ((-18 - mean) / 20)));
  let peak = 0;
  for (let i = 0; i < len; i++) peak = Math.max(peak, Math.abs((src[i] *= g)));
  const scale = peak > 0.97 ? 0.97 / peak : 1;
  return Float32Array.from(src.subarray(0, len), (v) => v * scale);
}
