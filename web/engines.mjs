// Hand each Wasm module its inputs and take the result. All computing is in src/.
// load takes a path from the root of the repository.
// The top pages of a memory are no part of the module's heap. build.sh keeps them free
// for the arrays that cross, so nothing here may start below them.
const PAGE = 65536;
const encode = (text) => Uint16Array.from({ length: text.length }, (_, i) => text.charCodeAt(i));

function desk({ memory }, pages) {
  let next;
  const empty = () => (next = memory.buffer.byteLength - pages * PAGE);
  function room(type, length) {
    const array = new type(memory.buffer, next, length);
    next = (next + array.byteLength + 7) & ~7;
    return array;
  }
  const put = (values) => {
    const array = room(values.constructor, values.length);
    array.set(values);
    return array;
  };
  return { empty, room, put };
}
const pass = (...arrays) => arrays.flatMap((x) => [x.byteOffset, x.length]);
// A function whose row has a failure answers with a tag in front, 0 for a success.
function check(tag, message) {
  if (tag) throw Error(message);
}

export function classifier(exports, source) {
  const { empty, room, put } = desk(exports, 1);
  return (pixels) => {
    empty();
    const inputs = [put(Uint8Array.from(source)), put(Uint8Array.from(pixels))];
    const scores = room(Float32Array, 10);
    check(exports.classify(...pass(...inputs, scores)), '判定できませんでした');
    return Array.from(scores);
  };
}

const digests = {
  'awa-g2p-5kb.ag2u':
    '778e5eb62cddd4be855b6207b2378e34803b0d54130a5158fb36afdfa4a5a92d',
  'awa-g2p.ag2u': 'a2ed297e4d302630a76875b77b0a49ba30b3b3560d61085a2fd6b9101185f1e9',
  'awa-voice-2kb.k2fn':
    '36847784fa9183f8fb38e3cf5fda0302f842e12db89fa5a9e01a3e89a3bb0bc0',
  'awa-voice-754b.a5v2':
    '8f57e53ce6f5be808f3307af4568244dc4b82242ef34392dc874b5c4a19facb7',
};

export async function speech(load) {
  const [reading, voice] = await Promise.all(
    ['wasm/reading.wasm', 'wasm/voice.wasm'].map(
      async (name) => (await WebAssembly.instantiate(await load(name))).instance.exports,
    ),
  );
  const front = desk(reading, 4),
    back = desk(voice, 96);
  const models = new Map();
  // The decoders trust the layout of these four files, so take no others.
  async function model(name) {
    if (!models.has(name)) {
      const data = Uint8Array.from(await load('models/' + name));
      const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
      const hex = Array.from(digest, (b) => b.toString(16).padStart(2, '0')).join('');
      if (hex !== digests[name]) throw Error('モデルのデータが一致しません');
      models.set(name, data);
    }
    return models.get(name);
  }
  return async (text, name, dictionary) => {
    if (!text.trim() || [...text].length > 80 || text.includes('\0'))
      throw Error('1〜80文字で入力してください');
    // Both files first, so nothing waits between the two calls, and ms is their time.
    const words = dictionary ? await model(dictionary) : new Uint8Array();
    const raw = await model(name);
    const start = performance.now();
    front.empty();
    const kana = front.room(Uint16Array, 8192),
      ids = front.room(Uint32Array, 8192),
      tones = front.room(Uint32Array, 8192);
    const inputs = [words, encode(text.normalize('NFKC')), encode(text)].map(front.put);
    const [unread, length, count] = reading.read(...pass(...inputs, kana, ids, tones));
    check(unread || !count, '読み上げられる文字を入力してください');

    back.empty();
    const phones = [ids, tones].map((x) => back.put(x.slice(0, count)));
    const pcm = back.room(Float32Array, 5000 * 256);
    const [unsaid, samples] = voice.speak(...pass(back.put(raw), ...phones, pcm));
    check(unsaid, '文章を短くしてください');
    return {
      kana: String.fromCharCode(...kana.subarray(0, length)),
      pcm: pcm.slice(0, samples),
      ms: performance.now() - start,
    };
  };
}
