import {readFileSync as read} from 'node:fs';
import assert from 'node:assert/strict';
import {gunzipSync} from 'node:zlib';
import {classifier,speech} from './engines.mjs';

const source=read('models/model.py');
assert.deepEqual(gunzipSync(read('models/model.py.gz')),source);
const digit=(await WebAssembly.instantiate(read('digit.wasm'))).instance.exports;
const predict=classifier(digit,source);
const image=new Uint8Array(784);
for(let y=4;y<24;y++) image.fill(255,y*28+12,y*28+16);
const scores=predict(image);
assert.equal(scores.indexOf(Math.max(...scores)),1);
if(process.argv[2]){
  const samples=gunzipSync(read(process.argv[2]));
  for(const [i,label] of [7,2,1,0,4,1,4,9,5,9].entries()){
    const scores=predict(samples.subarray(16+i*784,16+(i+1)*784));
    assert.equal(scores.indexOf(Math.max(...scores)),label);
  }
}
const say=await speech(read);
await assert.rejects(say('  '));
for(const [voice,n] of [['awa-voice-2kb.k2fn',41472],['awa-voice-754b.a5v2',39936]]){
  const {kana,pcm}=await say('今日はいい天気ですね。',voice,'awa-g2p-5kb.ag2u');
  assert.equal(kana,'キョーワイイテンキデスネ');
  assert.equal(pcm.length,n);
  assert.ok(pcm.every(x=>Number.isFinite(x)&&Math.abs(x)<=1));
  assert.ok(pcm.some(x=>Math.abs(x)>.1));
}
console.log('Passed');
