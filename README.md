# Lyren Tiny ML

[Open the demos](https://wogikaze.github.io/lyren-tiny-ml/)

A partial port of two inference pipelines to the Lyren full dialect and
WebAssembly. All processing runs locally in browser workers.

* [Philleo-993](https://github.com/jphilleo/mnist-golf-1000/tree/b0f1844cb754f9d545d58212ddb498da7beac420)
  supplies the original model.py as data under MNIST-LICENSE. No Python runs.
  digit.lyr computes the filter products, convolution layers, pooling and
  classifier. engines.mjs handles weight decoding, tensor layout, scheduling
  and summation over the 25 translations. Float32 reduction order may differ
  from PyTorch. The upstream accuracy has not been reproduced here.
* [awa-tts](https://github.com/sizumita/awa-tts/tree/9500af02f3c6d7047eee6002b3ea58826f73d630)
  supplies the models and runtime under Apache 2.0. reading.lyr handles
  particles and candidate selection. voice.lyr implements dot products,
  depthwise convolution, pitch interpolation and FFT butterflies. The modified
  C++ sources in src handle model decoding, text processing, inference
  scheduling and the rest of the vocoder. The acoustic and voice modules
  share linear memory. See NOTICE and LICENSE.

## Build

Use Linux x86-64, Clang 18 with wasm-ld, WABT and Node 22 or newer.
In a trusted [Lyren checkout](https://github.com/ubugeeei-prod/lyren/tree/f23775b3937f9f88d8fe6a78603622fd829f8291)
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
bash build.sh digit reading voice
node test.mjs
python3 -m http.server 8000 --bind 127.0.0.1
```

The build invokes the full-dialect parser, checker, settlement and next_coda
library filters directly, using the prelude. Coda optimizes and emits core
Wasm. WABT changes the voice memory to an import. Use a current browser
with Wasm tail calls. Pass t10k-images-idx3-ubyte.gz to test.mjs to also
check the first ten official MNIST test images.

sizes.mjs measures local files. The upstream awa baseline uses the byte lengths
of both original .cpp files and the shared header counted once, and both
original web/*.wasm files at the pinned revision. The page sums deployed
modules separately from the selected models. The model.py.gz file is for
comparison only. Transfer compression, UI and worker overhead are excluded.
