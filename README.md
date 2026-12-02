# askgpt-c

Native C11 rewrite of AskGPT (`terrible-harness`) focused on instant startup, zero `node_modules` bloat, and OpenAI-compatible `/chat/completions` streaming with tool calling.

## Build & Test

Requires `clang` (or `gcc`) and `libcurl` (`pkg-config libcurl`).

```bash
# Build with AddressSanitizer + UndefinedBehaviorSanitizer + strict warnings
make

# Run unit and mock HTTP SSE end-to-end tests
make test

# Build optimized release binary (no sanitizers)
make release
```

## Usage

```bash
# Interactive REPL
./askgpt

# One-shot prompt
./askgpt "Explain ELF dynamic linking in 3 bullets"

# Piped stdin or image
cat main.c | ./askgpt "Review this code"
cat screenshot.png | ./askgpt "What is on this screen?"

# Custom OpenAI-compatible endpoint
./askgpt -b http://127.0.0.1:8080/v1 -m local-model --yolo "List files here"
```

### CLI Flags

- `-p, --provider <name>` — `openai`, `groq`, `ollama`, `openrouter`, or `custom`
- `-m, --model <model>` — Model identifier
- `-b, --base-url <url>` — Override OpenAI-compatible base URL
- `-c, --config <path>` — Path to `config.json`
- `--stateless` — Skip reading/writing `.context.json`
- `--think` — Show reasoning output (`reasoning`, `reasoning_content`, `<think>`)
- `--yolo` — Auto-approve tool calls without `[y/N]` prompts
- `--clear` — Clear `.context.json` and exit
- `-v, --version`, `-h, --help`

### REPL Commands & Shortcuts

- `Ctrl+T` (during generation) — Toggle thinking visibility live and reveal buffered thoughts
- `Ctrl+C` (during generation) — Abort the current stream cleanly
- `/clear`, `/think`, `/reasoning`, `/tools`, `/model`, `/system`, `/system global|local`, `/help`, `/exit`
- `/file=<path>` and `/image=<path>` — Inline text files or attach images to a turn

### Configuration Compatibility

Reads existing AskGPT configs in order: `-c <path>`, `./config.json`, `$TERRIBLE_HARNESS_HOME/config.json` (`~/.terrible-harness/config.json`), `~/.askgpt/config.json`, plus `.env` and environment variables (`GROQ_API_KEY`, `OPENAI_API_KEY`, `OPENROUTER_API_KEY`, `OPENAI_BASE_URL`, `OLLAMA_HOST`, `ASKGPT_BASE_URL`, `ASKGPT_API_KEY`, `MODEL`).
