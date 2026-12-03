<p align="center">
  <img src="docs/images/banner.png" alt="terrible-harness" width="720">
</p>

# This is... a throwback, ngl

Welcome back to Terrible-Harness.

> [!NOTE]
> **I WILL still call it AskGPT.** Keeping the legacy intact.
>
> Wait. **I have a feeling this will be divergent.** Oh well.

If you haven't already make sure to read [the original README.](https://github.com/nanopowered08/askgpt)

It'll show you what the C remake is doing.

> [!WARNING]
> Anthropic support for AskGPT isn't here.

## Build It.

Easy: the only dependency is libcurl, so:

```bash
make release
```

For portable versions, make sure you have Zig installed or you have Alpine or any other musl-based system. Then run

```bash
make static
```

For Windows users, just cl the entire thing and hope it compiles. It IS likely to compile though, since it's ISO C11.

OR: MinGW's gcc works too.

## Benchmarking booting to the REPL

| app | mean (ms) | σ (ms) | min (ms) | max (ms) |
|---|---|---|---|---|
| askgpt-c | 48.7 | 11.2 | 34.1 | 76.2 |
| askgpt-c (with asan/ubsan) | 73.0 | 8.4 | 55.2 | 93.3 |
| askgpt | 1765.5 | 129.0 | 1645.3 | 2530.9 |

The original AskGPT built in TypeScript is about 24 times slower than AskGPT-C, built with ASan/UBsan.

The original AskGPT is also ~39 times slower than AskGPT-C in Release.

Basically AskGPT-C starts faster than you blinking.

## So why the fuck did you ask Gemini 4 Hydrogen to rewrite it?

...

**Because I was bored as fuck.**

## What isn't implemented yet?

Like 80% of AskGPT isn't implemented yet

What is there:

- The most classic MX: `cat src/main.c | askgpt "Read this hell of a monster"`
- Provider (Gemini routes to OpenAI's own endpoint: do not use!)
- Base URL being changable (CLI flags only)
- Everything else v1.1.0 of original AskGPT has (Image support via `cat`)

## Patch Notes!

Fuck SemVer, we're using our own scheme.
- (type).(minor).(major)
..where type is:
- 0: Source Code
- 1: Release + Artifact (0.001% likely)
- 2: Debug
Okay fr now.
- 0.0.2: Gemini support via their OpenAI endpoint
- 0.0.1: Antigravity massacred my usage quota

## Acknowledgements

- The neuron in my brain that just so happened to misfire
- My understimulation
- Antigravity
- Clang
- Gemini 4 Hydrogen, somehow a better MVP than Gemini 3.8 Flash
