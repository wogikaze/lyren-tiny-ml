const $ = (id) => document.getElementById(id);
const bytes = (n) => n.toLocaleString('en-US') + ' B';
const repo = 'https://github.com/wogikaze/lyren-tiny-ml/blob/main/';
const sizes = await (await fetch('sizes.json')).json();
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
$('js').textContent = bytes(sizes['engines.mjs']);
table('digits', [
  ['元の Python ＋ 重み', sizes['models/model.py'], 'models/model.py'],
  ['元の gzip', sizes['models/model.py.gz'], 'models/model.py.gz'],
  ['Lyren ソース', sizes['digit.lyr'], 'digit.lyr'],
  ['Lyren Wasm', sizes['digit.wasm']],
  ['Wasm ＋ Python データ', sizes['digit.wasm'] + sizes['models/model.py']],
]);
function update() {
  const selected = [$('voice').value, $('reading').value].filter(Boolean);
  const model = selected.reduce((sum, k) => sum + sizes['models/' + k], 0);
  const host =
    sizes['frontend.mjs'] +
    sizes['inference.mjs'] +
    sizes['vocoder.mjs'] +
    sizes['models.mjs'];
  const lyr =
    sizes['voice.wasm'] +
    sizes['reading.wasm'] +
    sizes['codec.wasm'] +
    sizes['prior.wasm'];
  table('speech', [
    ['元の C++（ヘッダー込み）', sizes.originalCpp],
    ['元の Wasm（音声＋読み）', sizes.originalWasm],
    ['Lyren 音声ソース', sizes['voice.lyr'], 'voice.lyr'],
    ['Lyren 読みソース', sizes['reading.lyr'], 'reading.lyr'],
    ['Lyren 復号ソース', sizes['codec.lyr'], 'codec.lyr'],
    ['Lyren 特徴量生成ソース', sizes['prior.lyr'], 'prior.lyr'],
    ['モデル復号 Wasm', sizes['codec.wasm']],
    ['特徴量生成 Wasm', sizes['prior.wasm']],
    ['音声 Wasm', sizes['voice.wasm']],
    ['読み Wasm', sizes['reading.wasm']],
    ['Lyren Wasm 合計', lyr],
    ['音声合成用 JS', host],
    ...selected.map((name, i) => [
      i ? '読み辞書' : '音声モデル',
      sizes['models/' + name],
      'models/' + name,
    ]),
    ['配信モデル合計（原版）', model],
    ['Wasm ＋ 配信モデル', lyr + model],
  ]);
}
$('voice').onchange = $('reading').onchange = update;
update();
const pad = $('pad'),
  ctx = pad.getContext('2d', { willReadFrequently: true });
const worker = () => new Worker('./worker.mjs', { type: 'module' });
const digit = worker(),
  tts = worker();
let rev = 0,
  timer,
  pen;
function point(e) {
  const r = pad.getBoundingClientRect();
  return [
    ((e.clientX - r.left) * 280) / r.width,
    ((e.clientY - r.top) * 280) / r.height,
  ];
}
pad.onpointerdown = (e) => {
  clearTimeout(timer);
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
};
pad.onpointerup = pad.onpointercancel = () => {
  pen = null;
  timer = setTimeout(() => {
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
    $('status').textContent = '判定中…';
    digit.postMessage({
      id: rev,
      pixels: g.getImageData(0, 0, 28, 28).data.filter((_, i) => i % 4 === 3),
    });
  }, 300);
};
$('clear').onclick = () => {
  clearTimeout(timer);
  rev++;
  ctx.clearRect(0, 0, 280, 280);
  $('answer').textContent = '–';
  $('status').textContent = '0 〜 9 の数字に対応';
};
digit.onmessage = ({ data: d }) => {
  if (d.id !== rev) return;
  $('answer').textContent = d.answer ?? '–';
  $('status').textContent =
    d.error || '25 通りの位置で判定 · ' + Math.round(d.ms) + ' ms';
};
let audio, source;
$('say').onclick = async () => {
  audio ??= new AudioContext();
  await audio.resume();
  source?.stop();
  $('say').disabled = true;
  $('kana').textContent = '合成中…';
  tts.postMessage({
    text: $('phrase').value,
    voice: $('voice').value,
    reading: $('reading').value,
  });
};
tts.onmessage = ({ data: d }) => {
  $('say').disabled = false;
  if (d.error) {
    $('kana').textContent = d.error;
    return;
  }
  const buffer = audio.createBuffer(1, d.pcm.length, 24000);
  buffer.copyToChannel(d.pcm, 0);
  source = audio.createBufferSource();
  source.buffer = buffer;
  source.connect(audio.destination);
  source.start();
  $('kana').textContent = d.kana + ' · ' + buffer.duration.toFixed(2) + ' 秒';
};
