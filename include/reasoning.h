#ifndef ASKGPT_REASONING_H
#define ASKGPT_REASONING_H

#include "strbuf.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    StrBuf buffer;
    bool visible;
    bool has_flushed_buffer;
    bool active;
    char *model_name;
} ReasoningManager;

void reasoning_init(ReasoningManager *rm, bool default_visible, const char *model_name);
void reasoning_free(ReasoningManager *rm);
void reasoning_start(ReasoningManager *rm);
void reasoning_chunk(ReasoningManager *rm, const char *chunk, size_t len);
void reasoning_set_visible(ReasoningManager *rm, bool val);
bool reasoning_toggle(ReasoningManager *rm);
void reasoning_end(ReasoningManager *rm);

typedef void (*ThinkChunkCb)(const char *chunk, size_t len, void *ctx);
typedef void (*ThinkEventCb)(void *ctx);

typedef struct {
    bool in_think;
    StrBuf pending;
    ThinkChunkCb on_think_chunk;
    ThinkEventCb on_think_start;
    ThinkEventCb on_think_end;
    void *ctx;
} InlineThinkFilter;

void think_filter_init(InlineThinkFilter *f,
                       ThinkChunkCb on_chunk,
                       ThinkEventCb on_start,
                       ThinkEventCb on_end,
                       void *ctx);
void think_filter_free(InlineThinkFilter *f);
char *think_filter_process(InlineThinkFilter *f, const char *incoming, size_t len, size_t *out_len);
char *think_filter_flush(InlineThinkFilter *f, size_t *out_len);

#endif /* ASKGPT_REASONING_H */
