// Lexicon and phone data adapted from awa-tts (Apache 2.0).
const words = Object.entries({
  二十歳: 'ハタチ',
  二十日: 'ハツカ',
  可愛い: 'カワイー',
  面白い: 'オモシロイ',
  大丈夫: 'ダイジョーブ',
  今日: 'キョー',
  明日: 'アシタ',
  昨日: 'キノー',
  今年: 'コトシ',
  日本: 'ニホン',
  大人: 'オトナ',
  一人: 'ヒトリ',
  二人: 'フタリ',
  友達: 'トモダチ',
  時計: 'トケー',
  眼鏡: 'メガネ',
  上手: 'ジョーズ',
  下手: 'ヘタ',
  今朝: 'ケサ',
  田舎: 'イナカ',
  土産: 'ミヤゲ',
  部屋: 'ヘヤ',
  笑顔: 'エガオ',
  紅葉: 'モミジ',
  梅雨: 'ツユ',
  相撲: 'スモー',
  浴衣: 'ユカタ',
  素敵: 'ステキ',
  綺麗: 'キレー',
  以下: 'イカ',
  以上: 'イジョー',
  以外: 'イガイ',
  以内: 'イナイ',
  音声: 'オンセー',
  合成: 'ゴーセー',
  場合: 'バアイ',
  大声: 'オーゴエ',
  二日: 'フツカ',
  三日: 'ミッカ',
  四日: 'ヨッカ',
  五日: 'イツカ',
  六日: 'ムイカ',
  七日: 'ナノカ',
  八日: 'ヨーカ',
  九日: 'ココノカ',
  十日: 'トーカ',
});
const C1 = [
  8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 18, 19, 18, 19, 18, 19, 18, 19, 18, 19, 20, 21,
  37, 33, 20, 21, 20, 21, 20, 21, 22, 23, 38, 33, 36, 39, 21, 22, 23, 22, 23, 24, 24,
  24, 24, 24, 25, 26, 27, 25, 26, 27, 32, 26, 27, 25, 26, 27, 25, 26, 27, 28, 28, 28,
  28, 28, 29, 29, 29, 29, 29, 29, 30, 30, 30, 30, 30, 31, 31, 9, 11, 12, 35, 34, 18, 18,
  34, 34, 34, 34,
];
const C2 = [
  -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 8, 8, 9,
  9, 10, 10, 11, 11, 12, 12, 8, 8, 9, 9, -1, 10, 10, 11, 11, 12, 12, 8, 9, 10, 11, 12,
  8, 8, 8, 9, 9, 9, 10, 10, 10, 11, 11, 11, 12, 12, 12, 8, 9, 10, 11, 12, 8, 8, 10, 10,
  12, 12, 8, 9, 10, 11, 12, 8, 8, -1, -1, -1, -1, 10, 8, 11, 8, 9, 11, 12,
];
const cp = (c) => c?.codePointAt(0) ?? 0;
const small = 'ァィゥェォャュョヮ';
const digits = 'ゼロ イチ ニ サン ヨン ゴ ロク ナナ ハチ キュー'.split(' ');
const letters =
  'エー ビー シー ディー イー エフ ジー エイチ アイ ジェー ケー エル エム エヌ オー ピー キュー アール エス ティー ユー ブイ ダブリュー エックス ワイ ゼット'.split(
    ' ',
  );
function number(str) {
  const [s, frac] = str.replaceAll(',', '').split('.');
  let text = '';
  if (s.startsWith('0') || s.length > 12) text = [...s].map((i) => digits[i]).join('');
  else
    for (let j = 2; j >= 0; j--) {
      let value = Math.floor(+s / 10000 ** j) % 10000;
      if (!value) continue;
      for (let i = 3; i >= 0; i--) {
        const d = Math.floor(value / 10 ** i) % 10;
        if (d)
          text += (d === 1 && i ? '' : digits[d]) + ['', 'ジュー', 'ヒャク', 'セン'][i];
      }
      text += ['', 'マン', 'オク'][j];
    }
  return text + (frac ? 'テン' + [...frac].map((i) => digits[i]).join('') : '');
}

function pairs(s) {
  const a = s.trim().split(/\s+/).map(Number),
    m = new Map();
  for (let i = 0; i < a.length; i += 2) m.set(a[i], a[i + 1]);
  return m;
}
export function lexicon(data) {
  const [entries, two, many, accents] = new TextDecoder().decode(data).split('\n!\n');
  const dict = new Map();
  for (const line of entries.split('\n')) {
    const [k, ...r] = line.split(' ');
    dict.set(
      +k,
      r.map((s) => [...s].map((c) => String.fromCodePoint(cp(c) + 0x3080)).join('')),
    );
  }
  return {
    dict,
    two: new Set(two.trim().split(' ').map(Number)),
    many: pairs(many),
    accents: pairs(accents),
  };
}
export function convert(e, m, text) {
  const s = text
    .normalize('NFKC')
    .replace(/\d+(?:,\d+)*(?:\.\d+)?/g, number)
    .replace(/([a-zA-Z])[ -](?=[a-zA-Z])/g, '$1/')
    .replace(/[a-zA-Z]+/g, (w) =>
      w
        .split(/(?<=[a-z])(?=[A-Z])|(?<=[A-Z]{2})(?=[A-Z][a-z])/)
        .map(ascii)
        .join(''),
    )
    .replace(/([一-龥])々/g, '$1$1');
  function keys(tag, p, c, n) {
    return [
      Number(e.context(tag, p, c, n)),
      Number(e.context(tag - 1, 0, c, n)),
      Number(e.context(tag - 2, p, c, 0)),
    ];
  }
  const tokens = [];
  for (let i = 0; i < s.length; i++) {
    const ch = s[i],
      c = cp(ch),
      p = cp(s[i - 1]),
      n = cp(s[i + 1]);
    const word = words.find(([k]) => s.startsWith(k, i));
    let value = '';
    if (word) {
      value = word[1];
      i += word[0].length - 1;
    } else if ('/、,。.!?'.includes(ch)) {
      tokens.push({ c, pause: ch !== '/' });
      continue;
    } else if (/[ぁ-ゖ]/.test(ch)) value = String.fromCodePoint(e.kana(p, c, n));
    else if (/[ァ-ヺー]/.test(ch)) value = ch;
    else if (m.dict.has(c)) {
      const r = m.dict.get(c),
        k = r.length;
      const fallback = e.choose(p, n, k, k, k, k);
      const hits = keys(3, p, c, n).map((key) =>
        k === 2 ? (m.two.has(key) ? 1 - fallback : k) : (m.many.get(key) ?? k),
      );
      value = r[k === 1 ? 0 : e.choose(p, n, k, ...hits)];
    } else continue;
    tokens.push({ c, value });
  }
  let result = '',
    part = '',
    mark = 0,
    pause = false;
  function flush() {
    if (!part) return;
    result +=
      (result ? (pause ? '_' : '/') : '') +
      (mark ? part.slice(0, mark) + "'" + part.slice(mark) : part);
    part = '';
    mark = 0;
    pause = false;
  }
  tokens.forEach(({ c, value, pause: stop }, i) => {
    if (value === undefined) {
      flush();
      if (stop) pause = true;
      return;
    }
    if (!value) return;
    const p = tokens[i - 1]?.c ?? 0,
      n = tokens[i + 1]?.c ?? 0;
    const hit = keys(6, p, c, n).find((k) => m.accents.has(k));
    const action = e.accent(p, c, n, m.accents.get(hit) ?? 0);
    if (action & 4) flush();
    let at = Math.min(action & 3, value.length);
    if (!mark && at) {
      if (at < value.length && small.includes(value[at])) at++;
      mark = part.length + at;
    }
    part += value;
  });
  flush();
  return result + (/\?$/.test(s.trim()) ? '？' : /!$/.test(s.trim()) ? '！' : '');
}

function pair(h, s) {
  const i = small.indexOf(s),
    v = [8, 9, 10, 11, 12, 8, 10, 12, 8][i];
  const k = 'キギシジチヂニヒビピミリ'.indexOf(h);
  if (k >= 0 && [3, 5, 6, 7].includes(i))
    return [[40, 41, 37, 33, 38, 33, 46, 42, 43, 44, 45, 47][k], v];
  for (const [letters, allowed, ids] of [
    ['フヴツ', 'ァィェォ', [32, 34, 39]],
    ['フテデ', 'ャュョ', [48, 49, 50]],
    ['テデスズ', 'ィ', [22, 23, 20, 21]],
    ['トド', 'ゥ', [22, 23]],
    ['ウ', 'ィェォ', [31]],
    ['イ', 'ェ', [29]],
    ['クグ', 'ァィゥェォヮ', [51, 52]],
  ]) {
    if (letters.includes(h) && allowed.includes(s)) return [ids[letters.indexOf(h)], v];
  }
}
function moras(s) {
  const list = [];
  let last = 0;
  for (let i = 0; i < s.length; i++) {
    let m = small.includes(s[i + 1]) && pair(s[i], s[i + 1]);
    if (m) i++;
    else if (s[i] === 'ー') {
      if (list.at(-1)?.[0] === 35) m = [35];
      else if (last) m = [last];
      else continue;
    } else {
      const k = cp(s[i]) - 0x30a1;
      m = C2[k] < 0 ? [C1[k]] : [C1[k], C2[k]];
    }
    if (m.at(-1) >= 8 && m.at(-1) <= 12) last = m.at(-1);
    list.push(m);
  }
  return list;
}
export function phones(e, text) {
  const s = text
    .trim()
    .replace(/[ぁ-ゖ]/g, (c) => String.fromCodePoint(cp(c) + 96))
    .replace(/[^ァ-ヺー'\/ 　_、,。.?？!！]/g, '');
  const seq = [];
  for (const [, word, end] of s.matchAll(/([ァ-ヺー']+)([^ァ-ヺー']*)/g)) {
    const ms = moras(word.replaceAll("'", ''));
    const n = moras(word.split("'")[0]).length;
    ms.forEach((m, i) =>
      seq.push({
        m,
        p: e.tone(i, ms.length, n >= ms.length ? 0 : n, +word.endsWith("'")),
        sep: i + 1 === ms.length && end ? (/[^\/ 　]/.test(end) ? 5 : 3) : 0,
      }),
    );
  }
  if (!seq.length) throw Error('読み上げられる文字を入力してください');
  seq.at(-1).sep = 0;
  const ids = [1],
    pit = [0];
  const voiceless = [18, 20, 22, 25, 27, 32, 37, 38, 39, 40, 42, 44, 48, 49, 51];
  function candidate(i) {
    const { m, p, sep } = seq[i],
      next = seq[i + 1]?.m;
    if (m.length !== 2 || ![9, 10].includes(m[1]) || !voiceless.includes(m[0]))
      return false;
    return next && sep !== 5
      ? p !== 3 && voiceless.includes(next[0])
      : m[0] === 20 && m[1] === 10;
  }
  let last = -2;
  seq.forEach(({ m, p, sep }, i) => {
    if (i > last + 1 && candidate(i)) {
      const next = seq[i + 1];
      last =
        next &&
        sep !== 5 &&
        [20, 37, 25, 32, 42, 48].includes(next.m[0]) &&
        candidate(i + 1)
          ? i + 1
          : i;
    }
    if (last === i) m[1] += 5;
    for (const id of m) {
      ids.push(id);
      pit.push(p);
    }
    if (sep) {
      ids.push(sep);
      pit.push(0);
    }
  });
  const fin = /[?？]$/.test(s) ? 6 : /[!！]$/.test(s) ? 7 : /[。. ]$/.test(s) ? 5 : 0;
  if (fin) {
    ids.push(fin);
    pit.push(0);
  }
  ids.push(2);
  pit.push(0);
  return { ids, pit };
}

const cv = {
  k: 'カキクケコ',
  g: 'ガギグゲゴ',
  s: 'サシスセソ',
  z: 'ザジズゼゾ',
  t: ['タ', 'ティ', 'トゥ', 'テ', 'ト'],
  d: ['ダ', 'ディ', 'ドゥ', 'デ', 'ド'],
  n: 'ナニヌネノ',
  h: 'ハヒフヘホ',
  b: 'バビブベボ',
  p: 'パピプペポ',
  m: 'マミムメモ',
  r: 'ラリルレロ',
  l: 'ラリルレロ',
  c: 'カシクセコ',
  y: ['ヤ', 'イ', 'ユ', 'イェ', 'ヨ'],
  w: ['ワ', 'ウィ', 'ウ', 'ウェ', 'ウォ'],
  f: ['ファ', 'フィ', 'フ', 'フェ', 'フォ'],
  v: ['ヴァ', 'ヴィ', 'ヴ', 'ヴェ', 'ヴォ'],
  j: ['ジャ', 'ジ', 'ジュ', 'ジェ', 'ジョ'],
  x: ['クサ', 'クシ', 'クス', 'クセ', 'クソ'],
};
function ascii(word) {
  if (word.length === 1 || !/[aiueoy]/i.test(word) || /^[A-Z]{1,3}$/.test(word))
    return [...word.toUpperCase()].map((c) => letters[cp(c) - 65]).join('');
  const s = word.toLowerCase(),
    vowels = 'aiueo';
  let out = '';
  for (let i = 0; i < s.length;) {
    const [a, b, c] = s.slice(i, i + 3),
      part = s.slice(i),
      key = part.slice(0, 2);
    const v = vowels.indexOf(c),
      u = vowels.indexOf(b);
    const add = (value, n) => {
      out += value;
      i += n;
    };
    if (/^[ts]ion/.test(part)) add('ション', 4);
    else if (/^[lx]tsu/.test(part)) add('ッ', 4);
    else if (/^tch/.test(part)) add('ッ', 1);
    else if (/^ght/.test(part)) add('ト', 3);
    else if (/^[lx]tu/.test(part)) add('ッ', 3);
    else if (a === b && !'aiueoy'.includes(a))
      add(
        a === 'n' ? 'ン' : !'lmrf'.includes(a) && 'aiueoyhr'.includes(c) ? 'ッ' : '',
        1,
      );
    else if (key === 'sh' || key === 'ch') {
      const head = a === 's' ? 'シ' : 'チ';
      add(
        head + (v < 0 ? (a === 's' ? 'ュ' : '') : ['ャ', '', 'ュ', 'ェ', 'ョ'][v]),
        v < 0 ? 2 : 3,
      );
    } else if (key === 'ts' && v >= 0) add('ツ' + ['ァ', 'ィ', '', 'ェ', 'ォ'][v], 3);
    else if (key === 'th')
      add(v < 0 ? 'ス' : part === 'the' ? 'ザ' : cv.s[v], v < 0 ? 2 : 3);
    else if (key === 'ph') add(v < 0 ? 'フ' : cv.f[v], v < 0 ? 2 : 3);
    else if (key === 'wh' && v >= 0) add(v === 4 ? 'ホ' : cv.w[v], 3);
    else if (key === 'qu')
      add('ク' + (v >= 0 && v !== 2 ? cv.w[v] : ''), v < 0 ? 2 : 3);
    else if (b === 'y' && cv[a] && v >= 0 && v !== 1) {
      const head = { c: 'チ', t: 'チ', d: 'ヂ', f: 'フ', v: 'ヴ' }[a] ?? cv[a][1];
      add(head + 'ャィュェョ'[v], 3);
    } else if (b === 'y' && v < 0 && cv[a]) add(cv[a][1], 2);
    else if (key === 'ck') add('ク', 2);
    else if (key === 'ng' && v < 0) add('ング', 2);
    else if (key === 'ee' || key === 'oo') add(a === 'e' ? 'イー' : 'ウー', 2);
    else if (u >= 0 && cv[a]) add(cv[a][u], 2);
    else if (a === 'r' && i && 'aiueoy'.includes(s[i - 1]) && !'aiueoy'.includes(b))
      add('ー', 1);
    else if (a === 'x') add('クス', 1);
    else
      add('アブクドエフグ イジクルムンオプクルストウブウ イザ'[cp(a) - 97].trim(), 1);
  }
  return out;
}
