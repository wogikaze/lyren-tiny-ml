# Lyren Tiny ML

[Open the demos](https://wogikaze.github.io/lyren-tiny-ml/)

Two inference pipelines using Lyren full-dialect WebAssembly and JavaScript
in browser workers. All five Wasm modules are compiled from the checked-in
Lyren files. The build and the browser require no C++ runtime or compiler.

* [Philleo-993](https://github.com/jphilleo/mnist-golf-1000/tree/b0f1844cb754f9d545d58212ddb498da7beac420)
  supplies the original model.py as data under MNIST-LICENSE. No Python runs.
  digit.lyr computes the filter products, convolution layers, pooling and
  classifier. engines.mjs handles weight decoding, tensor layout, scheduling
  and summation over the 25 translations. Float32 reduction order may differ
  from PyTorch. The upstream accuracy has not been reproduced here.
* [awa-tts](https://github.com/sizumita/awa-tts/tree/9500af02f3c6d7047eee6002b3ea58826f73d630)
  supplies model parameters, linguistic tables and the reference algorithms
  under Apache 2.0. See NOTICE and LICENSE. reading.lyr implements the
  context keys, particle and candidate decisions, accent and mora tone.
  voice.lyr implements the neural kernels, spectral projection, excitation,
  radix-2 FFT, minimum-phase cepstrum, filtering and overlap-add.
  frontend.mjs normalizes text, looks up the dictionary and assembles phones.
  inference.mjs and vocoder.mjs allocate the tensor and audio buffers,
  schedule the layers and frames, and perform remaining arithmetic including
  duration rounding and final loudness control.

## Data

The worker requests the selected files directly from models/. They are
byte-identical to web/models/ at the awa-tts revision linked above.

| File | Bytes |
| --- | ---: |
| awa-voice-754b.a5v2 | 754 |
| awa-voice-2kb.k2fn | 2,016 |
| awa-g2p-5kb.ag2u | 5,619 |
| awa-g2p.ag2u | 6,377 |

* models.mjs verifies each file against its pinned SHA-256, reads the layout
  and passes slices to Wasm. Only these four revisions are supported. Use
  HTTPS or localhost for the Web Crypto API. The worker caches decoded data
  in memory across utterances and skips the dictionary for kana input.
* codec.lyr implements MSB-first Rice decoding, cumulative frequency tables,
  30-bit arithmetic decoding, prefix reconstruction, reading indices,
  half-precision conversion, dequantization and the A5V2 projection fold.
* prior.lyr expands the base durations and articulatory features. For A5V2
  it generates harmonic and noise envelopes and projects them onto cosine
  bases by Gauss-Jordan elimination. No expanded models are stored.
* model_test.mjs checks all decoded data against the upstream loader outputs.
  Voice digests cover active Float32 tensor values in sorted tensor name
  order, without unused array padding. Dictionary digests cover the JSON
  arrays of entries, binary overrides, multiple-choice overrides and accents.
* reference.json records nine upstream browser Wasm outputs under Node 25
  with their reading, sample count and SHA-256 of mono 24 kHz Float32 PCM.
  Math-library differences across engines can affect exact sample hashes.

## Build

Use Linux x86-64, WABT and Node 22 or newer.
In a trusted [Lyren checkout](https://github.com/ubugeeei-prod/lyren/tree/f7e055f80cece0b9cf39afbdb08aa93c4244b3082f68c2c0549b49f5f227239f)
run these commands.

```bash
./x boot
for tool in optimize compile; do
  "$(cat .work/boot-path)" build "//coda/graph:$tool" --profile release
done
export ROOT="$PWD"
```

In this repository run the following commands in the same shell.

```bash
bash build.sh
node test.mjs
python3 -m http.server 8000 --bind 127.0.0.1
```

The build invokes the full-dialect parser, checker, settlement and next_coda
library filters directly, using the prelude. Coda optimizes and emits core
Wasm. link.mjs binds the math_ declarations to scalar JavaScript math
and numeric conversion imports before optimization and sets the workspace
for speech to 32 MiB. WABT validates each emitted module. Use a current browser
with Wasm tail calls. Pass t10k-images-idx3-ubyte.gz to test.mjs to also
check the first ten official MNIST test images.

sizes.mjs measures local files. The upstream awa baseline uses the byte lengths
of both original .cpp files and the shared header counted once, and both
original web/*.wasm files at the pinned revision. The page sums deployed
modules separately from the selected models. The model.py.gz file is for
comparison only. Transfer compression, UI and worker overhead are excluded.
