#include "reasoning.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void reasoning_init(ReasoningManager *rm, bool default_visible, const char *model_name) {
    sb_init(&rm->buffer);
    rm->visible = default_visible;
    rm->has_flushed_buffer = false;
    rm->active = false;
    rm->model_name = xstrdup(model_name ? model_name : "unknown");
}

void reasoning_free(ReasoningManager *rm) {
    sb_free(&rm->buffer);
    free(rm->model_name);
    rm->model_name = NULL;
}

static void write_formatted_thinking(const char *s, size_t len) {
    fputs("\033[2;3m", stdout);
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\n') {
            fputs("\n\033[0;2;35m\xE2\x94\x82 \033[0;2;3m", stdout);
        } else {
            putchar((unsigned char)s[i]);
        }
    }
    fputs("\033[0m", stdout);
    fflush(stdout);
}

void reasoning_start(ReasoningManager *rm) {
    if (rm->active) return;
    rm->active = true;
    if (rm->visible) {
        fputs("\033[2;35m\xE2\x95\xAD\xE2\x94\x80 Thinking \xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\n\xE2\x94\x82 \033[0m", stdout);
        fflush(stdout);
    } else {
        fputs("\033[2;3m[Thinking in progress... Press Ctrl+T to reveal]\033[0m\r", stdout);
        fflush(stdout);
    }
}

void reasoning_chunk(ReasoningManager *rm, const char *chunk, size_t len) {
    if (!chunk || len == 0) return;
    sb_append_n(&rm->buffer, chunk, len);
    if (rm->visible) {
        if (!rm->active) reasoning_start(rm);
        write_formatted_thinking(chunk, len);
    }
}

void reasoning_set_visible(ReasoningManager *rm, bool val) {
    if (rm->visible == val) return;
    rm->visible = val;
    if (rm->visible && !rm->has_flushed_buffer && rm->buffer.len > 0) {
        rm->has_flushed_buffer = true;
        fputs("\r\033[K", stdout);
        fputs("\033[2;35m\xE2\x95\xAD\xE2\x94\x80 Thinking (Revealed) \xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\n\xE2\x94\x82 \033[0m", stdout);
        write_formatted_thinking(rm->buffer.data, rm->buffer.len);
        rm->active = true;
    }
}

bool reasoning_toggle(ReasoningManager *rm) {
    reasoning_set_visible(rm, !rm->visible);
    return rm->visible;
}

void reasoning_end(ReasoningManager *rm) {
    if (!rm->active) return;
    if (rm->visible) {
        fputs("\n\033[2;35m\xE2\x95\xB0\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\n\033[0m\n", stdout);
        fflush(stdout);
    } else {
        fputs("\r\033[K", stdout);
        fflush(stdout);
    }

    if (rm->buffer.len > 0) {
        /* Trim-check: only persist if non-whitespace exists */
        bool has_text = false;
        for (size_t i = 0; i < rm->buffer.len; i++) {
            unsigned char c = (unsigned char)rm->buffer.data[i];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                has_text = true;
                break;
            }
        }
        if (has_text) {
            save_reasoning_file(rm->buffer.data, rm->model_name, REASONING_FILE);
        }
    }

    rm->active = false;
}

/* --- Inline <think> filter --- */

void think_filter_init(InlineThinkFilter *f,
                       ThinkChunkCb on_chunk,
                       ThinkEventCb on_start,
                       ThinkEventCb on_end,
                       void *ctx) {
    f->in_think = false;
    sb_init(&f->pending);
    f->on_think_chunk = on_chunk;
    f->on_think_start = on_start;
    f->on_think_end = on_end;
    f->ctx = ctx;
}

void think_filter_free(InlineThinkFilter *f) {
    sb_free(&f->pending);
}

static size_t partial_tag_len(const char *s, size_t len, const char *tag, size_t tag_len) {
    size_t max = len < tag_len - 1 ? len : tag_len - 1;
    for (size_t k = max; k > 0; k--) {
        if (memcmp(s + len - k, tag, k) == 0) return k;
    }
    return 0;
}

static const char *find_sub(const char *hay, size_t hay_len, const char *needle, size_t needle_len) {
    if (hay_len < needle_len) return NULL;
    for (size_t i = 0; i <= hay_len - needle_len; i++) {
        if (memcmp(hay + i, needle, needle_len) == 0) return hay + i;
    }
    return NULL;
}

char *think_filter_process(InlineThinkFilter *f, const char *incoming, size_t len, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!incoming || len == 0) return xstrdup("");

    StrBuf combined;
    sb_init(&combined);
    if (f->pending.len > 0) sb_append_n(&combined, f->pending.data, f->pending.len);
    sb_append_n(&combined, incoming, len);
    sb_clear(&f->pending);

    StrBuf out;
    sb_init(&out);

    const char *text = combined.data ? combined.data : "";
    size_t tlen = combined.len;
    size_t i = 0;

    static const char OPEN_TAG[] = "<think>";
    static const char CLOSE_TAG[] = "</think>";
    const size_t open_len = sizeof(OPEN_TAG) - 1;
    const size_t close_len = sizeof(CLOSE_TAG) - 1;

    while (i < tlen) {
        if (!f->in_think) {
            const char *found = find_sub(text + i, tlen - i, OPEN_TAG, open_len);
            if (!found) {
                size_t rem = tlen - i;
                size_t hold = partial_tag_len(text + i, rem, OPEN_TAG, open_len);
                sb_append_n(&out, text + i, rem - hold);
                if (hold > 0) sb_append_n(&f->pending, text + tlen - hold, hold);
                break;
            }
            size_t before = (size_t)(found - (text + i));
            sb_append_n(&out, text + i, before);
            f->in_think = true;
            if (f->on_think_start) f->on_think_start(f->ctx);
            i += before + open_len;
        } else {
            const char *found = find_sub(text + i, tlen - i, CLOSE_TAG, close_len);
            if (!found) {
                size_t rem = tlen - i;
                size_t hold = partial_tag_len(text + i, rem, CLOSE_TAG, close_len);
                size_t emit_len = rem - hold;
                if (emit_len > 0 && f->on_think_chunk) {
                    f->on_think_chunk(text + i, emit_len, f->ctx);
                }
                if (hold > 0) sb_append_n(&f->pending, text + tlen - hold, hold);
                break;
            }
            size_t inside = (size_t)(found - (text + i));
            if (inside > 0 && f->on_think_chunk) {
                f->on_think_chunk(text + i, inside, f->ctx);
            }
            f->in_think = false;
            if (f->on_think_end) f->on_think_end(f->ctx);
            i += inside + close_len;
        }
    }

    sb_free(&combined);
    if (out_len) *out_len = out.len;
    return sb_take(&out);
}

char *think_filter_flush(InlineThinkFilter *f, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (f->pending.len == 0) return xstrdup("");
    if (f->in_think) {
        if (f->on_think_chunk) {
            f->on_think_chunk(f->pending.data, f->pending.len, f->ctx);
        }
        sb_clear(&f->pending);
        return xstrdup("");
    }
    if (out_len) *out_len = f->pending.len;
    return sb_take(&f->pending);
}
