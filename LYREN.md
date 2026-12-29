# What this port found in Lyren

Measured in December 2026 at revision d183e5b33, on the way
`lsp_parse`, `lsp_check`, `lsp_settle`, `next_coda` in Library mode, `optimize`,
`compile`. Each line has the smallest program that shows it where that is short.
Since fdaf55741 the type `vector` is called `vec`, and src/ says so too.

## Faults

* **`next_coda` refuses a range of a vector.** `f xs[a..b]` with a `vector` passes the
  checker and ends with `unsupported expression`. Fixed in
  [47cb0c472](https://github.com/ubugeeei-prod/lyren/pull/4293), which this repository needs.
* **Numeric conversions of chapter 15 are missing.** `| x -> f64 x` for an `f32` or a
  `u32`, and `f64.round x`, end with `rejected type`. next_coda can lower them already.
  Workarounds go through `bits.f64`, see `real` and `single` in src/scalar.lyr.
* **A spent proof budget looks like a wrong program.** The searches of a unit have
  12,288 steps together. After them a guarded `xs[i]` ends with `rejected effect` at a
  place without a fault, and moving the declaration to the front makes it pass. About
  290 copies of a guarded copy loop show it. A `limit` would name the cause. A row
  with `fail bounds` avoids it, which src/acoustic.lyr and src/vocoder.lyr do.
* **`vector.truncate` passes the checker and not `next_coda`.** Fixed in f60d082b1.
* **The arms of a `match` cannot be a range and a call.** `match b with | true ->
  xs[0..0] | false -> whole xs` ends with `unsupported expression`.
* **A start without a type stops a range.** After `let from := match b with | true -> 0
  | false -> 2`, `xs[from..from + 1]` is unsupported until `from : u32`.
* **`decide_bool (48 ≤ c ∧ c ≤ 57)` is unsupported**, while a conjunction of two
  equalities in the same place is fine.

## Limits that a program of this size meets

* A unit has 131,071 bytes, 32,768 tokens and 32,760 nodes. The speech engine is about
  2,000 nodes above that even without unused declarations, so it takes two modules.
  Units that call each other would remove the need for bundle.mjs as well.
* The heap of a library ends at a constant, the end of the pages that the module asks
  for, and the memory has no room to grow. link.mjs moves the constant. An option for
  the pages and a region for the host would do.
* Since 5bb539b8a a module has no JSON, so link.mjs changes its text between coda_dis
  and coda_asm. The JSON of next_coda ended at 256 KiB with `limit steps@0`, which did
  not say so.
* An arena counts slots and never takes one back, so one at the top level runs out after
  some calls. Each call has to make its own.

## Missing in the standard library

* A fast tier of `sin`, `cos`, `exp` and `log`. env.std.math took 368 to 1,139 ns for a
  call where the browser takes 25 to 39. src/scalar.lyr takes 31 to 39 ns and differs
  from V8 in under 1% of the arguments, by 2.2e-16 of the value at most.
* The sine and the cosine of one angle together, and a scalar `sqrt` that is the
  instruction. `simd.lane 0 (simd.sqrt (simd.splat 2 x))` reaches it.
* A vector of n equal elements, or room for n of them. Each one takes a push now.
* NFKC in the full dialect. JavaScript does it here.
* A command that builds a library for a browser from units of the full dialect.

## Messages

`fail oom` without `()` gives `unsupported effects` for the whole declaration,
`f mut xs[a..b] y` gives `unsupported type`, and `4.0 / 127.0` as an `f32` argument gives
`unsupported expression`. None names the cause.
