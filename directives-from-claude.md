# directives.md: port every provider into askgpt-c

Read this whole file before writing any code. Work in phases. After each phase: build, run tests, commit, then stop and report what changed before starting the next phase.

## Context

- Project: `/home/projects/askgpt-c` (native C rewrite of AskGPT). This is the only project you modify.
- Reference: `/home/projects/askgpt` (the TypeScript version). Read-only. Read `src/config.ts` and `src/providers/` there first so the C version uses the same config keys and provider names. Existing `config.json` files must keep working.
- Only read files inside these two project folders. Do not open anything else in `/home`.
- Currently working: OpenAI-compatible streaming, tool loop, reasoning toggle, REPL, tests (7 passing).
- Out of scope for this task: web search tools, MCP, image generation, context summarization, diffs mode. Do not start these.

## Rules

- C11, libcurl, and the existing `json.c` / `strbuf.c`. No new dependencies.
- Keep building with `-fsanitize=address,undefined -Wall -Wextra -Wshadow -Wformat=2`. Zero warnings, zero sanitizer errors.
- Check every allocation and every libcurl return code. Never log API keys, not even partially.
- On any non-200 response, print the HTTP status and the response body (truncated) so the user can see the provider's real error.
- Keep `--yolo`, `[y/N]` tool confirmation, and the write-before-read guard behaving exactly as they do now.
- Do not rewrite files wholesale to make a small change. Prefer small, reviewable edits. If a refactor touches more than three files, say so before doing it.
- Commit after each phase with a clear message.

## Phase 0: baseline

1. Make sure the repo is under git. If not, `git init` and commit the current state as "baseline".
2. Run `make test`. All tests must pass before moving on.

## Phase 1: OpenAI-compatible presets

Groq, OpenAI, OpenRouter, Ollama, and "custom" all use the OpenAI chat-completions format. Add them as presets (base URL, key env var, default model), not new protocol code.

- Mirror the provider names and config fields used in the TypeScript `config.ts`.
- Suggested defaults (verify against the TS repo and each provider's current docs before hardcoding):
  - groq: `https://api.groq.com/openai/v1`, `GROQ_API_KEY`
  - openai: `https://api.openai.com/v1`, `OPENAI_API_KEY`
  - openrouter: `https://openrouter.ai/api/v1`, `OPENROUTER_API_KEY`
  - ollama: `http://localhost:11434/v1`, no key required
  - custom: user supplies base URL and key
- The setup wizard and `--help` must list all providers.
- Ollama must work with no API key (do not send an empty `Authorization` header).

Done when: each preset resolves to the right URL and key, and `make test` passes.

## Phase 2: provider interface refactor (no behavior change)

Before adding new protocols, split the OpenAI-specific code out of `openai.c` behind a small interface, for example a struct of function pointers:

- build the request (URL, headers, JSON body) from the message history and tool schemas
- parse one streamed event and emit deltas: text, reasoning, tool call fragments, finish reason
- append an assistant message with tool calls and the matching tool results to the history

Requirements:

- The OpenAI path must behave identically afterward. All 7 existing tests must pass unchanged.
- The REPL, tool loop, `.context.json` handling, and reasoning manager must not know which provider is active.
- Do not copy-paste the loop for new providers. New providers only implement the interface.

## Phase 3: Anthropic (native Messages API)

Verify details against Anthropic's current API docs (use web search) before coding. Expected differences from OpenAI format:

- Auth uses an `x-api-key` header plus an `anthropic-version` header, not `Authorization: Bearer`.
- The system prompt is a top-level field, not a message.
- `max_tokens` is required.
- Streaming uses typed SSE events (for example `message_start`, `content_block_start`, `content_block_delta`, `content_block_stop`, `message_delta`) instead of `choices[0].delta`.
- Tool calls arrive as `tool_use` content blocks whose arguments stream as partial JSON; accumulate the partial JSON per content block and parse only when the block stops.
- Tool results go back in a user message as `tool_result` blocks referencing the `tool_use` id.
- Thinking output arrives as its own content block type; route it into the existing reasoning manager so Ctrl+T and `.reasoning.json` keep working.

Done when: a mock Anthropic SSE server test covers a 2-step tool-calling turn, plus a test where events are split mid-line across network chunks.

## Phase 4: Google (Gemini)

1. First try Google's OpenAI-compatible endpoint as a base-URL preset (look up the current URL in Google's docs). Test plain chat, streaming, and tool calling through it.
2. Only if that endpoint lacks something we need (for example thinking output or a tool-calling feature), implement native Gemini: `functionCall` / `functionResponse` parts, the `streamGenerateContent` endpoint, and the API key sent as a header, not in the URL.
3. Report what you found before building anything native.

## Testing requirements

- One mock-server test per new wire format, in the style of the existing forked mock SSE test.
- Each protocol test must cover: plain text streaming, a 2-step tool call, an SSE event split across chunks, a non-200 error response, and an abort mid-stream.
- Add a malformed-input test for each new parser (truncated JSON, unknown event types, missing fields). Unknown event types must be ignored, not crash.
- `make test` must pass under ASan and UBSan with no leaks reported.

## Docs

- Update `README.md` with a provider table: name, base URL, key env var, protocol (openai-compatible / anthropic / google).
- Note any provider quirks you discovered while implementing.

## Report format after each phase

1. What changed (files touched).
2. Test results.
3. Anything you were unsure about or deviated from in this file.
4. What the next phase will do.
