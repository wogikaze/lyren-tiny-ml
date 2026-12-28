export function classifier(e, source) {
  const m = new Float32Array(e.memory.buffer);
  const w = m.subarray(1024, 2010);
  const scales = [32.493, .079368, 1, 1, .15962, .0407925, .62967];
  let start = 0;
  for (const [i, end] of [10,226,706,778,786,978,986].entries()) {
    for (; start < end; start++)
      w[start] = (source[start + 4] - 71) * Math.fround(scales[i]);
  }
  const k = m.subarray(2048,2624);
  for (let i=0;i<576;i++)
    k[i] = e.kernel(w.byteOffset,986,786+3*Math.floor(i/9),10+i%9+27*Math.floor(i/72));
  const a = m.subarray(3000,10200), b = m.subarray(11000,18200);
  const features = m.subarray(19000,19048);

  function conv(x,y,n,first=false) {
    y.fill(0);
    const count = first ? 1 : 8;
    const filter = first ? w.byteOffset+706*4 : k.byteOffset;
    e.layer(x.byteOffset,x.length,y.byteOffset,y.length,filter,count*72,
      w.byteOffset+4*(first?778:978),8,n,count,0,0,0);
  }
  return pixels => {
    const scores = new Float32Array(10);
    for(let dy=-2;dy<=2;dy++) for(let dx=-2;dx<=2;dx++) {
      a.fill(0);
      for(let y=0;y<28;y++) for(let x=0;x<28;x++)
        a[(y+1)*30+x+1]=pixels[((y+28-dy)%28)*28+(x+28-dx)%28]/255;
      conv(a,b,30,true);
      for(const n of [30,16]) {
        conv(b,a,n);
        conv(a,b,n);
        const s=n/2+1;
        a.fill(0);
        for(let c=0;c<8;c++) for(let y=0;y<s-2;y++) for(let x=0;x<s-2;x++)
          a[c*s*s+(y+1)*s+x+1]=e.pool(b.byteOffset,b.length,c*n*n+(2*y+1)*n+2*x+1,n);
        b.set(a);
      }
      for(let i=0;i<48;i++)
        features[i]=e.average(b.byteOffset,b.length,Math.floor(i/6)*81+10+Math.floor(i%6/2)*18+i%2*3);
      for(let i=0;i<10;i++)
        scores[i]+=e.linear(features.byteOffset,48,w.byteOffset,986,226+48*i,0,w[i]);
    }
    return Array.from(scores);
  };
}

export async function speech(load) {
  const memory=new WebAssembly.Memory({initial: 16});
  const env={memory};
  for(const name of ['sin','cos','log','log10','exp','pow','floor','round'])
    env['js_'+name]=Math[name];
  async function module(name) {
    return (await WebAssembly.instantiate(await load(name+'.wasm'),{env})).instance.exports;
  }
  Object.assign(env,await module('voice'));
  Object.assign(env,await module('reading'));
  const t=await module('acoustic'), g=await module('g2p');
  function input(e,mem,data) {
    const ptr=e.wasm_alloc(data.length+1);
    if(!ptr) throw Error('Memory');
    const bytes=new Uint8Array(mem.buffer);
    bytes.set(data,ptr);
    bytes[ptr+data.length]=0;
    return ptr;
  }
  function init(e,mem,data,fn) {
    e.wasm_reset_all();
    if(!fn(input(e,mem,data),data.length)) throw Error('Model');
  }
  return async (text,voice,reading) => {
    if(!text.trim() || [...text].length>80 || text.includes('\0')) throw Error('1〜80文字で入力してください');
    const enc=new TextEncoder();
    let kana=text;
    if(reading) {
      init(g,g.memory,await load('models/'+reading),g.g2p_load);
      g.wasm_reset();
      const n=g.g2p_convert(input(g,g.memory,enc.encode(text)));
      if(n>0) kana=new TextDecoder().decode(new Uint8Array(g.memory.buffer,g.g2p_out_ptr(),n));
    }
    init(t,memory,await load('models/'+voice),t.tts_load);
    t.wasm_reset();
    const n=t.tts_synth(input(t,memory,enc.encode(kana)));
    if(n<=0) throw Error('読み上げられる文字を入力してください');
    const pcm=new Float32Array(memory.buffer,t.tts_pcm_ptr(),n).slice();
    return {kana,pcm};
  };
}
