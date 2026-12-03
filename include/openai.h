#ifndef ASKGPT_OPENAI_H
#define ASKGPT_OPENAI_H

#include "attachments.h"
#include "config.h"
#include "reasoning.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *id;
    char *name;
    char *thought_signature; /* Gemini: echoed back via extra_content.google */
    StrBuf arguments;
} ToolCallAccum;

typedef struct {
    ToolCallAccum *calls;
    size_t call_count;
    size_t call_cap;
    StrBuf step_text;
    char *finish_reason;
    char *api_error;
    bool aborted;
    ReasoningManager *rm;
    InlineThinkFilter think_filter;
} StreamTurnState;

void stream_turn_init(StreamTurnState *st, ReasoningManager *rm);
void stream_turn_free(StreamTurnState *st);
void openai_process_sse_json(const char *json_text, size_t len, void *ctx);

bool openai_run_turn(const AskGptConfig *cfg,
                     const ChatContext *history,
                     const char *user_text,
                     const ImageAttachment *images,
                     size_t image_count,
                     const char *system_prompt,
                     bool enable_tools,
                     ReasoningManager *rm,
                     char **out_assistant_text,
                     bool *out_aborted,
                     char *errbuf,
                     size_t errbuf_sz);

#endif /* ASKGPT_OPENAI_H */
