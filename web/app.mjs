const $ = (id) => document.getElementById(id);
const bytes = (n) => n.toLocaleString('en-US') + ' B';
const repo = 'https://github.com/wogikaze/lyren-tiny-ml/tree/main/';
const sizes = await (await fetch(new URL('sizes.json', import.meta.url))).json();
function table(id, rows) {
  $(id).innerHTML = rows
    .map(
      ([title, value, file]) =>
        '<div><dt>' +
        (file ? '<a href="' + repo + file + '">' + title + '</a>' : title) +
        '</dt><dd>' +
        bytes(value) +
        '</dd></div>',
    )
    .join('');
}
$('js').textContent = bytes(sizes['web/engines.mjs']);
table('digits', [
  ['元の Python ＋ 重み', sizes['models/model.py'], 'models/model.py'],
  ['元の gzip', sizes['models/model.py.gz'], 'models/model.py.gz'],
  ['Lyren ソース', sizes['src/digit.lyr'], 'src/digit.lyr'],
  ['Lyren Wasm', sizes['wasm/digit.wasm']],
  ['Wasm ＋ Python データ', sizes['wasm/digit.wasm'] + sizes['models/model.py']],
]);
function update() {
  const selected = [$('voice').value, $('reading').value].filter(Boolean);
  const model = selected.reduce((sum, k) => sum + sizes['models/' + k], 0);
  const lyr = sizes['wasm/voice.wasm'] + sizes['wasm/reading.wasm'];
  const source = Object.keys(sizes)
    .filter((x) => x.startsWith('src/') && x !== 'src/digit.lyr')
    .reduce((sum, x) => sum + sizes[x], 0);
  table('speech', [
    ['元の C++（ヘッダー込み）', sizes.originalCpp],
    ['元の Wasm（音声＋読み）', sizes.originalWasm],
    ['Lyren ソース', source, 'src'],
    ['読み Wasm', sizes['wasm/reading.wasm']],
    ['音声 Wasm', sizes['wasm/voice.wasm']],
    ['Lyren Wasm 合計', lyr],
    ...selected.map((name, i) => [
      i ? '読み辞書' : '音声モデル',
      sizes['models/' + name],
      'models/' + name,
    ]),
    ['配信モデル合計（原版）', model],
    ['Wasm ＋ 配信モデル', lyr + model],
  ]);
}
$('voice').onchange = $('reading').onchange = () => {
  update();
  prepare();
};
update();
const pad = $('pad'),
  ctx = pad.getContext('2d', { willReadFrequently: true });
const worker = () =>
  new Worker(new URL('worker.mjs', import.meta.url), { type: 'module' });
const digit = worker(),
  tts = worker();
let rev = 0,
  pen,
  busy = false,
  again = false;
function point(e) {
  const r = pad.getBoundingClientRect();
  return [
    ((e.clientX - r.left) * 280) / r.width,
    ((e.clientY - r.top) * 280) / r.height,
  ];
}
// The drawing as 28 × 28 pixels, 20 of them for its longer side and its weight in the
// middle. Nothing if the pad is empty.
function shrunk() {
  const data = ctx.getImageData(0, 0, 280, 280).data;
  let l = 280,
    t = 280,
    r = 0,
    b = 0,
    xm = 0,
    ym = 0,
    sum = 0;
  for (let y = 0; y < 280; y++)
    for (let x = 0; x < 280; x++) {
      const a = data[4 * (y * 280 + x) + 3];
      if (!a) continue;
      l = Math.min(x, l);
      r = Math.max(x, r);
      t = Math.min(t, y);
      b = Math.max(b, y);
      xm += x * a;
      ym += y * a;
      sum += a;
    }
  if (!sum) return;
  const scale = 20 / Math.max(r - l + 1, b - t + 1);
  const c = document.createElement('canvas');
  c.width = c.height = 28;
  const g = c.getContext('2d');
  g.imageSmoothingQuality = 'high';
  g.drawImage(
    pad,
    14 - (xm / sum) * scale,
    14 - (ym / sum) * scale,
    280 * scale,
    280 * scale,
  );
  return g.getImageData(0, 0, 28, 28).data.filter((_, i) => i % 4 === 3);
}
// Judge what is drawn so far, once a frame at most and one request at a time. A stroke
// that comes while the worker is at it asks again when the answer is here.
function judge() {
  if (busy) {
    again = true;
    return;
  }
  busy = true;
  requestAnimationFrame(() => {
    again = false;
    const pixels = shrunk();
    if (pixels) digit.postMessage({ id: rev, pixels });
    else busy = false;
  });
}
pad.onpointerdown = (e) => {
  rev++;
  pen = e.pointerId;
  pad.setPointerCapture(pen);
  ctx.strokeStyle = 'white';
  ctx.lineWidth = 23;
  ctx.lineCap = 'round';
  ctx.beginPath();
  ctx.moveTo(...point(e));
  pad.onpointermove(e);
};
pad.onpointermove = (e) => {
  if (e.pointerId !== pen) return;
  ctx.lineTo(...point(e));
  ctx.stroke();
  judge();
};
pad.onpointerup = pad.onpointercancel = () => {
  pen = null;
  judge();
};
$('clear').onclick = () => {
  rev++;
  again = false;
  ctx.clearRect(0, 0, 280, 280);
  $('answer').textContent = '–';
  $('status').textContent = '0 〜 9 の数字に対応';
};
digit.onmessage = ({ data: d }) => {
  busy = false;
  if (again) judge();
  if (d.id !== rev) return;
  $('answer').textContent = d.answer ?? '–';
  $('status').textContent =
    d.error || '25 通りの位置で判定 · ' + d.ms.toFixed(1) + ' ms';
};
digit.postMessage({ warm: true });
// The worker makes the sound of what the page shows before anyone asks for it, so a
// click only has to play it. made is the last answer and asked what the worker is at.
let audio, source, made, asked, timer;
let playing = false;
const wanted = () =>
  JSON.stringify([$('phrase').value, $('voice').value, $('reading').value]);
function prepare() {
  const key = wanted();
  if (asked || (made?.key === key && !made.error)) return;
  asked = key;
  const [text, voice, reading] = JSON.parse(key);
  tts.postMessage({ key, text, voice, reading });
}
function wake() {
  audio ??= new AudioContext();
  audio.resume();
}
function play() {
  playing = false;
  if (made.error) {
    $('kana').textContent = made.error;
    return;
  }
  const buffer = audio.createBuffer(1, made.pcm.length, 24000);
  buffer.copyToChannel(made.pcm, 0);
  source = audio.createBufferSource();
  source.buffer = buffer;
  source.connect(audio.destination);
  source.start();
  $('kana').textContent =
    made.kana +
    ' · ' +
    buffer.duration.toFixed(2) +
    ' 秒 · 合成 ' +
    Math.round(made.ms) +
    ' ms';
}
tts.onmessage = ({ data: d }) => {
  asked = null;
  made = d;
  if (d.key !== wanted()) prepare();
  else if (playing) play();
};
$('say').onpointerdown = wake;
$('say').onclick = () => {
  wake();
  source?.stop();
  if (made?.key === wanted() && !made.error) return play();
  playing = true;
  $('kana').textContent = '合成中…';
  prepare();
};
$('phrase').oninput = () => {
  clearTimeout(timer);
  timer = setTimeout(prepare, 120);
};
prepare();
