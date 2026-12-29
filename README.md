# Lyren Tiny ML

[Open the demos](https://wogikaze.github.io/lyren-tiny-ml/)

Two inference pipelines written in Lyren's full dialect and compiled to
WebAssembly. JavaScript hands a module its input files and takes the result.
Neither the build nor the browser needs a C++ runtime or compiler.

| Module | Call | From | To |
| --- | --- | --- | --- |
| digit.wasm | `classify` | weights, 28 × 28 pixels | ten scores |
| reading.wasm | `read` | dictionary, text | reading, phones and tones |
| voice.wasm | `speak` | voice, phones and tones | 24 kHz mono samples |

A digit takes one call and an utterance two. No module has an import, so Wasm
never calls JavaScript. `read` and `speak` are two modules since both together are
about 6% above the 32,760 syntax nodes that Lyren takes in one unit.

* [Philleo-993](https://github.com/jphilleo/mnist-golf-1000/tree/b0f1844cb754f9d545d58212ddb498da7beac420)
  supplies the original model.py as data under MNIST-LICENSE. No Python runs.
  src/digit.lyr decodes the weights and computes the filters, the layers and
  the sum over 25 translations. Float32 reduction order may differ from
  PyTorch. The upstream accuracy has not been reproduced here.
* [awa-tts](https://github.com/sizumita/awa-tts/tree/9500af02f3c6d7047eee6002b3ea58826f73d630)
  supplies model parameters, linguistic tables and the reference algorithms
  under Apache 2.0. See NOTICE and LICENSE.

| Source | Part |
| --- | --- |
| src/spelling.lyr | readings of numbers and Latin words |
| src/dictionary.lyr, src/reading.lyr | readings and accents of kanji in their context |
| src/phones.lyr | lexicon, accent phrases, morae, tones, devoicing |
| src/codec.lyr, src/model.lyr, src/prior.lyr | weights and generated features of a voice |
| src/kernels.lyr, src/acoustic.lyr | the network, durations, pitch and spectra |
| src/vocoder.lyr | excitation, FFT, minimum phase filters, overlap-add, loudness |
| src/scalar.lyr, src/memory.lyr | sin, cos, exp, log and vectors |

engines.mjs checks the length and the NFKC form of a text and the SHA-256 of a
model, and copies arrays in and out.

## Data

The worker requests the selected files directly from models/. They are
byte-identical to web/models/ at the awa-tts revision linked above.

| File | Bytes |
| --- | ---: |
| awa-voice-754b.a5v2 | 754 |
| awa-voice-2kb.k2fn | 2,016 |
| awa-g2p-5kb.ag2u | 5,619 |
| awa-g2p.ag2u | 6,377 |

* engines.mjs verifies each file against its pinned SHA-256, since the decoders
  trust the layout of these four revisions. Use HTTPS or localhost for the Web
  Crypto API. The files stay in memory, and each call decodes them again.
* codec.lyr implements MSB-first Rice decoding, cumulative frequency tables,
  30-bit arithmetic decoding, prefix reconstruction, reading indices,
  half-precision conversion, dequantization and the A5V2 projection fold.
* prior.lyr expands the base durations and articulatory features. For A5V2
  it generates harmonic and noise envelopes and projects them onto cosine
  bases by Gauss-Jordan elimination. No expanded models are stored.
* reference.json records nine utterances with their reading, sample count and
  SHA-256 of mono 24 kHz Float32 PCM. A fifth field is the hash of the upstream
  browser Wasm under Node 25 where it is another one. There two or three samples
  differ by less than 4e-12, since scalar.lyr does not round every sine as V8
  does. The modules use no math of the browser, so the hashes hold in all of them.

## Layout

| Path | Holds |
| --- | --- |
| index.html | the page, which GitHub Pages serves from the root of the repository |
| web/ | app.mjs for the page, worker.mjs, engines.mjs, style.css and sizes.json |
| wasm/ | the three built modules |
| models/ | the original model files, as upstream publishes them |
| src/ | the Lyren sources of all three modules |
| tools/ | build.sh with bundle.mjs, link.mjs and sizes.mjs |
| test/ | test.mjs and reference.json |

The scripts find the other files from their own place, so they run from any directory.
A path that the worker loads or that sizes.json names starts at the root.

## Build

Use Linux x86-64, WABT and Node 22 or newer.
In a trusted [Lyren checkout](https://github.com/ubugeeei-prod/lyren) at revision
836459ad9 or later run these commands. The modules here come from that revision.
LYREN.md lists what the port ran into.

```bash
./x boot
for tool in coda_dis coda_asm compile; do
  "$(cat .work/boot-path)" build "//coda/graph:$tool" --profile release
done
export ROOT="$PWD"
```

In this repository run the following commands in the same shell.

```bash
bash tools/build.sh
node test/test.mjs
python3 -m http.server 8000 --bind 127.0.0.1
```

bundle.mjs joins the modules with the parts of Lyren's standard library that
they use. The full-dialect parser, checker, settlement and next_coda library
filters compile this unit, and Coda optimizes it and emits core Wasm. link.mjs
moves the end of the heap, which next_coda puts at the end of the pages that a
library needs itself, and keeps the pages behind it for the arrays that JavaScript
passes. It reads the text of a module, so coda_dis and coda_asm stand around it.
WABT validates each module. Use a current browser with tail calls and vectors in
Wasm. Pass t10k-images-idx3-ubyte.gz to test.mjs to also check the first ten
official MNIST test images.

sizes.mjs measures local files. The upstream awa baseline uses the byte lengths
of both original .cpp files and the shared header counted once, and both
web/*.wasm files of upstream at the pinned revision. The page sums deployed
modules separately from the selected models. The model.py.gz file is for
comparison only. Transfer compression, UI and worker overhead are excluded.
