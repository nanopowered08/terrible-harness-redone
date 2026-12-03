#include "openai.h"
#include "http_sse.h"
#include "json.h"
#include "strbuf.h"
#include "tools.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void stream_turn_init(StreamTurnState *st, ReasoningManager *rm) {
    memset(st, 0, sizeof(*st));
    sb_init(&st->step_text);
    st->rm = rm;
    /* Forward inline <think> chunks to ReasoningManager */
    think_filter_init(
        &st->think_filter,
        NULL,
        NULL,
        NULL,
        st
    );
}

static void on_inline_think_start(void *ctx) {
    StreamTurnState *st = (StreamTurnState *)ctx;
    if (st->rm) reasoning_start(st->rm);
}

static void on_inline_think_chunk(const char *chunk, size_t len, void *ctx) {
    StreamTurnState *st = (StreamTurnState *)ctx;
    if (st->rm) reasoning_chunk(st->rm, chunk, len);
}

static void on_inline_think_end(void *ctx) {
    StreamTurnState *st = (StreamTurnState *)ctx;
    if (st->rm) reasoning_end(st->rm);
}

static void ensure_think_callbacks(StreamTurnState *st) {
    st->think_filter.on_think_start = on_inline_think_start;
    st->think_filter.on_think_chunk = on_inline_think_chunk;
    st->think_filter.on_think_end = on_inline_think_end;
    st->think_filter.ctx = st;
}

void stream_turn_free(StreamTurnState *st) {
    if (!st) return;
    for (size_t i = 0; i < st->call_count; i++) {
        free(st->calls[i].id);
        free(st->calls[i].name);
        free(st->calls[i].thought_signature);
        sb_free(&st->calls[i].arguments);
    }
    free(st->calls);
    sb_free(&st->step_text);
    free(st->finish_reason);
    free(st->api_error);
    think_filter_free(&st->think_filter);
    memset(st, 0, sizeof(*st));
}

static ToolCallAccum *ensure_tool_call_slot(StreamTurnState *st, size_t idx) {
    if (idx >= st->call_cap) {
        size_t next = st->call_cap ? st->call_cap * 2 : 4;
        while (next <= idx) next *= 2;
        ToolCallAccum *p = realloc(st->calls, next * sizeof(ToolCallAccum));
        if (!p) return NULL;
        for (size_t i = st->call_cap; i < next; i++) {
            memset(&p[i], 0, sizeof(ToolCallAccum));
            sb_init(&p[i].arguments);
        }
        st->calls = p;
        st->call_cap = next;
    }
    if (idx >= st->call_count) {
        st->call_count = idx + 1;
    }
    return &st->calls[idx];
}

static void emit_content_text(StreamTurnState *st, const char *raw, size_t len) {
    if (!raw || len == 0 || st->aborted) return;
    ensure_think_callbacks(st);
    size_t out_len = 0;
    char *filtered = think_filter_process(&st->think_filter, raw, len, &out_len);
    if (filtered && out_len > 0) {
        if (st->rm && st->rm->active && !st->think_filter.in_think) {
            reasoning_end(st->rm);
        }
        fwrite(filtered, 1, out_len, stdout);
        fflush(stdout);
        sb_append_n(&st->step_text, filtered, out_len);
    }
    free(filtered);
}

void openai_process_sse_json(const char *json_text, size_t len, void *ctx) {
    StreamTurnState *st = (StreamTurnState *)ctx;
    if (!json_text || len == 0 || st->aborted) return;

    char *copy = xstrndup(json_text, len);
    if (!copy) return;

    char err[128];
    JsonValue *root = json_parse(copy, err, sizeof(err));
    free(copy);
    if (!root || root->type != JSON_OBJECT) {
        json_free(root);
        return;
    }

    JsonValue *err_obj = json_object_get(root, "error");
    if (err_obj && err_obj->type == JSON_OBJECT) {
        const char *emsg = json_object_get_string(err_obj, "message");
        if (emsg && !st->api_error) st->api_error = xstrdup(emsg);
        json_free(root);
        return;
    }

    JsonValue *choices = json_object_get(root, "choices");
    if (!choices || choices->type != JSON_ARRAY || choices->u.array.count == 0) {
        json_free(root);
        return;
    }

    JsonValue *choice0 = choices->u.array.items[0];
    if (!choice0 || choice0->type != JSON_OBJECT) {
        json_free(root);
        return;
    }

    const char *fr = json_object_get_string(choice0, "finish_reason");
    if (fr && *fr) {
        free(st->finish_reason);
        st->finish_reason = xstrdup(fr);
    }

    /* Streaming uses delta; non-streaming fallback uses message */
    JsonValue *delta = json_object_get(choice0, "delta");
    if (!delta || delta->type != JSON_OBJECT) {
        delta = json_object_get(choice0, "message");
    }
    if (!delta || delta->type != JSON_OBJECT) {
        json_free(root);
        return;
    }

    /* Native reasoning fields across OpenAI/Groq/DeepSeek/vLLM/OpenRouter */
    JsonValue *rval = json_object_get(delta, "reasoning");
    if (!rval || rval->type != JSON_STRING) {
        rval = json_object_get(delta, "reasoning_content");
    }
    if (rval && rval->type == JSON_STRING && rval->u.string.len > 0) {
        if (st->rm) {
            if (!st->rm->active) reasoning_start(st->rm);
            reasoning_chunk(st->rm, rval->u.string.ptr, rval->u.string.len);
        }
    }

    /* Text content */
    JsonValue *cval = json_object_get(delta, "content");
    if (cval && cval->type == JSON_STRING && cval->u.string.len > 0) {
        emit_content_text(st, cval->u.string.ptr, cval->u.string.len);
    }

    /* Tool calls delta accumulation */
    JsonValue *tcalls = json_object_get(delta, "tool_calls");
    if (tcalls && tcalls->type == JSON_ARRAY) {
        for (size_t i = 0; i < tcalls->u.array.count; i++) {
            JsonValue *tc = tcalls->u.array.items[i];
            if (!tc || tc->type != JSON_OBJECT) continue;
            double idx_d = json_object_get_number(tc, "index", (double)i);
            size_t idx = idx_d >= 0 ? (size_t)idx_d : i;
            ToolCallAccum *acc = ensure_tool_call_slot(st, idx);
            if (!acc) continue;

            const char *id = json_object_get_string(tc, "id");
            if (id && *id && !acc->id) {
                acc->id = xstrdup(id);
            }
            /* Gemini 3: opaque thought_signature must be echoed back verbatim */
            JsonValue *extra = json_object_get(tc, "extra_content");
            if (extra && extra->type == JSON_OBJECT) {
                JsonValue *goog = json_object_get(extra, "google");
                if (goog && goog->type == JSON_OBJECT) {
                    const char *sig = json_object_get_string(goog, "thought_signature");
                    if (sig && *sig && !acc->thought_signature) {
                        acc->thought_signature = xstrdup(sig);
                    }
                }
            }
            JsonValue *fn = json_object_get(tc, "function");
            if (fn && fn->type == JSON_OBJECT) {
                const char *fname = json_object_get_string(fn, "name");
                if (fname && *fname) {
                    if (!acc->name) acc->name = xstrdup(fname);
                }
                JsonValue *fargs = json_object_get(fn, "arguments");
                if (fargs && fargs->type == JSON_STRING && fargs->u.string.len > 0) {
                    sb_append_n(&acc->arguments, fargs->u.string.ptr, fargs->u.string.len);
                }
            }
        }
    }

    json_free(root);
}

static bool on_stream_key(int ch, void *ctx) {
    StreamTurnState *st = (StreamTurnState *)ctx;
    if (ch == 0x14) { /* Ctrl+T */
        if (st->rm) {
            bool vis = reasoning_toggle(st->rm);
            printf("\n\033[35mThinking visibility is now: %s\033[0m\n", vis ? "ON" : "OFF");
            fflush(stdout);
        }
        return false;
    }
    if (ch == 0x03) { /* Ctrl+C */
        st->aborted = true;
        printf("\n\033[33m[Interrupted by user]\033[0m\n");
        fflush(stdout);
        return true;
    }
    return false;
}

static char *build_chat_url(const char *base_url) {
    const char *base = (base_url && *base_url) ? base_url : "https://api.openai.com/v1";
    size_t len = strlen(base);
    while (len > 0 && base[len - 1] == '/') len--;
    const char suffix[] = "/chat/completions";
    if (len >= sizeof(suffix) - 1 &&
        memcmp(base + len - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) == 0) {
        return xstrndup(base, len);
    }
    StrBuf sb;
    sb_init(&sb);
    sb_append_n(&sb, base, len);
    sb_append(&sb, suffix);
    return sb_take(&sb);
}

static JsonValue *build_user_content_json(const char *text,
                                          const ImageAttachment *images,
                                          size_t image_count) {
    if (!images || image_count == 0) {
        return json_new_string(text ? text : "");
    }
    JsonValue *arr = json_new_array();
    JsonValue *tpart = json_new_object();
    json_object_set(tpart, "type", json_new_string("text"));
    json_object_set(tpart, "text", json_new_string(text && *text ? text : "Describe this image."));
    json_array_push(arr, tpart);

    for (size_t i = 0; i < image_count; i++) {
        JsonValue *ipart = json_new_object();
        json_object_set(ipart, "type", json_new_string("image_url"));
        JsonValue *iurl = json_new_object();
        StrBuf uri;
        sb_init(&uri);
        sb_appendf(&uri, "data:%s;base64,%s",
                   images[i].media_type ? images[i].media_type : "image/png",
                   images[i].base64_data ? images[i].base64_data : "");
        char *uri_s = sb_take(&uri);
        json_object_set(iurl, "url", json_new_string(uri_s ? uri_s : ""));
        free(uri_s);
        json_object_set(ipart, "image_url", iurl);
        json_array_push(arr, ipart);
    }
    return arr;
}

static void merge_provider_options(JsonValue *payload, const AskGptConfig *cfg) {
    if (!cfg->provider_options || cfg->provider_options->type != JSON_OBJECT) return;
    JsonValue *src = cfg->provider_options;
    JsonValue *sub = cfg->provider ? json_object_get(src, cfg->provider) : NULL;
    if (sub && sub->type == JSON_OBJECT) {
        src = sub;
    }
    for (size_t i = 0; i < src->u.object.count; i++) {
        const char *k = src->u.object.pairs[i].key;
        if (strcmp(k, "model") == 0 || strcmp(k, "messages") == 0 || strcmp(k, "stream") == 0) {
            continue;
        }
        /* Skip provider-nested sub-objects if they belong to another provider */
        if (src == cfg->provider_options && src->u.object.pairs[i].value->type == JSON_OBJECT &&
            (strcmp(k, "google") == 0 || strcmp(k, "anthropic") == 0 ||
             strcmp(k, "openai") == 0 || strcmp(k, "groq") == 0)) {
            continue;
        }
        json_object_set(payload, k, json_clone(src->u.object.pairs[i].value));
    }
}

static char *make_step_signature(const StreamTurnState *st) {
    StrBuf sb;
    sb_init(&sb);
    for (size_t i = 0; i < st->call_count; i++) {
        sb_appendf(&sb, "%s:%s|",
                   st->calls[i].name ? st->calls[i].name : "",
                   st->calls[i].arguments.data ? st->calls[i].arguments.data : "");
    }
    return sb_take(&sb);
}

static void extract_http_error(const HttpSseResult *res, const char *api_error, char *errbuf, size_t errbuf_sz) {
    if (api_error && *api_error) {
        snprintf(errbuf, errbuf_sz, "%s", api_error);
        return;
    }
    if (res->curl_error) {
        snprintf(errbuf, errbuf_sz, "%s", res->curl_error);
        return;
    }
    if (res->raw_body && res->raw_body[0]) {
        char jerr[64];
        JsonValue *parsed = json_parse(res->raw_body, jerr, sizeof(jerr));
        if (parsed && parsed->type == JSON_OBJECT) {
            JsonValue *eo = json_object_get(parsed, "error");
            const char *msg = eo ? json_object_get_string(eo, "message") : json_object_get_string(parsed, "message");
            if (msg && *msg) {
                snprintf(errbuf, errbuf_sz, "HTTP %ld: %s", res->http_status, msg);
                json_free(parsed);
                return;
            }
        }
        json_free(parsed);
        snprintf(errbuf, errbuf_sz, "HTTP %ld: %.300s", res->http_status, res->raw_body);
        return;
    }
    snprintf(errbuf, errbuf_sz, "HTTP %ld", res->http_status);
}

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
                     size_t errbuf_sz) {
    *out_assistant_text = NULL;
    if (out_aborted) *out_aborted = false;
    if (errbuf && errbuf_sz > 0) errbuf[0] = '\0';

    char *url = build_chat_url(cfg->base_url);
    if (!url) {
        snprintf(errbuf, errbuf_sz, "Out of memory");
        return false;
    }

    JsonValue *api_messages = json_new_array();
    if (system_prompt && *system_prompt) {
        JsonValue *sys = json_new_object();
        json_object_set(sys, "role", json_new_string("system"));
        json_object_set(sys, "content", json_new_string(system_prompt));
        json_array_push(api_messages, sys);
    }

    if (history) {
        for (size_t i = 0; i < history->count; i++) {
            JsonValue *m = json_new_object();
            json_object_set(m, "role", json_new_string(history->items[i].role));
            json_object_set(m, "content", json_new_string(history->items[i].content));
            json_array_push(api_messages, m);
        }
    }

    JsonValue *cur_user = json_new_object();
    json_object_set(cur_user, "role", json_new_string("user"));
    json_object_set(cur_user, "content", build_user_content_json(user_text, images, image_count));
    json_array_push(api_messages, cur_user);

    JsonValue *tool_schemas = enable_tools ? tools_build_openai_schema() : NULL;

    StrBuf full_reply;
    StrBuf tool_notes;
    sb_init(&full_reply);
    sb_init(&tool_notes);

    ReadTracker read_tracker;
    read_tracker_init(&read_tracker);

    int max_steps = cfg->max_steps > 0 ? cfg->max_steps : DEFAULT_MAX_STEPS;
    char *last_sig = NULL;
    int repeat_count = 0;
    bool ok = true;

    for (int step = 0; step < max_steps; step++) {
        JsonValue *payload = json_new_object();
        json_object_set(payload, "model", json_new_string(cfg->model));
        json_object_set(payload, "messages", json_clone(api_messages));
        json_object_set(payload, "stream", json_new_bool(true));
        if (tool_schemas) {
            json_object_set(payload, "tools", json_clone(tool_schemas));
        }
        merge_provider_options(payload, cfg);

        char *body = json_stringify(payload, false);
        json_free(payload);
        if (!body) {
            snprintf(errbuf, errbuf_sz, "Failed to serialize request JSON");
            ok = false;
            break;
        }

        StreamTurnState st;
        stream_turn_init(&st, rm);

        HttpSseResult http_res;
        bool http_ok = http_post_sse(url, cfg->api_key, body, openai_process_sse_json, on_stream_key, &st, &http_res);
        free(body);

        /* Non-SSE JSON fallback if server returned 200 JSON without event-stream */
        if (http_ok && !http_res.saw_sse && http_res.raw_body && http_res.raw_body[0]) {
            openai_process_sse_json(http_res.raw_body, strlen(http_res.raw_body), &st);
        }

        /* Flush held <think> text */
        if (!st.aborted && !http_res.aborted) {
            ensure_think_callbacks(&st);
            size_t left_len = 0;
            char *left = think_filter_flush(&st.think_filter, &left_len);
            if (left && left_len > 0) {
                fwrite(left, 1, left_len, stdout);
                fflush(stdout);
                sb_append_n(&st.step_text, left, left_len);
            }
            free(left);
        }

        if (rm && rm->active) {
            reasoning_end(rm);
        }

        if (st.aborted || http_res.aborted) {
            if (out_aborted) *out_aborted = true;
            http_sse_result_free(&http_res);
            stream_turn_free(&st);
            break;
        }

        if (!http_ok || st.api_error) {
            extract_http_error(&http_res, st.api_error, errbuf, errbuf_sz);
            http_sse_result_free(&http_res);
            stream_turn_free(&st);
            ok = false;
            break;
        }
        http_sse_result_free(&http_res);

        if (st.step_text.len > 0) {
            if (full_reply.len > 0 && !isspace((unsigned char)full_reply.data[full_reply.len - 1])) {
                sb_append(&full_reply, "\n\n");
            }
            sb_append_n(&full_reply, st.step_text.data, st.step_text.len);
        }

        /* Check if any tool calls were requested */
        bool has_calls = false;
        for (size_t i = 0; i < st.call_count; i++) {
            if (st.calls[i].name && st.calls[i].name[0]) {
                has_calls = true;
                break;
            }
        }
        if (!has_calls) {
            stream_turn_free(&st);
            break;
        }

        if (step + 1 >= max_steps) {
            printf("\n\033[33m[Step limit] Stopped after %d tool steps.\033[0m\n", step + 1);
            stream_turn_free(&st);
            break;
        }

        char *sig = make_step_signature(&st);
        if (sig && last_sig && strcmp(sig, last_sig) == 0) {
            repeat_count++;
        } else {
            repeat_count = 1;
        }
        free(last_sig);
        last_sig = sig;
        if (repeat_count >= 3) {
            printf("\n\033[33m[Loop detected] Same tool call repeated 3 times; stopping turn.\033[0m\n");
            stream_turn_free(&st);
            break;
        }

        /* Append assistant message with tool_calls to api_messages */
        JsonValue *asst_msg = json_new_object();
        json_object_set(asst_msg, "role", json_new_string("assistant"));
        if (st.step_text.len > 0) {
            json_object_set(asst_msg, "content", json_new_string(st.step_text.data));
        } else {
            json_object_set(asst_msg, "content", json_new_null());
        }
        JsonValue *tc_arr = json_new_array();
        for (size_t i = 0; i < st.call_count; i++) {
            if (!st.calls[i].name || !st.calls[i].name[0]) continue;
            char id_buf[64];
            if (!st.calls[i].id || !st.calls[i].id[0]) {
                snprintf(id_buf, sizeof(id_buf), "call_%d_%zu", step, i);
                free(st.calls[i].id);
                st.calls[i].id = xstrdup(id_buf);
            }
            JsonValue *tc_obj = json_new_object();
            json_object_set(tc_obj, "id", json_new_string(st.calls[i].id));
            json_object_set(tc_obj, "type", json_new_string("function"));
            JsonValue *fn_obj = json_new_object();
            json_object_set(fn_obj, "name", json_new_string(st.calls[i].name));
            json_object_set(fn_obj, "arguments",
                            json_new_string(st.calls[i].arguments.data && st.calls[i].arguments.len > 0
                                                ? st.calls[i].arguments.data
                                                : "{}"));
            json_object_set(tc_obj, "function", fn_obj);
            if (st.calls[i].thought_signature) {
                JsonValue *goog = json_new_object();
                json_object_set(goog, "thought_signature",
                                json_new_string(st.calls[i].thought_signature));
                JsonValue *extra = json_new_object();
                json_object_set(extra, "google", goog);
                json_object_set(tc_obj, "extra_content", extra);
            }
            json_array_push(tc_arr, tc_obj);
        }
        json_object_set(asst_msg, "tool_calls", tc_arr);
        json_array_push(api_messages, asst_msg);

        /* Execute each tool call and append role="tool" results */
        for (size_t i = 0; i < st.call_count; i++) {
            if (!st.calls[i].name || !st.calls[i].name[0]) continue;
            const char *tname = st.calls[i].name;
            const char *targs = st.calls[i].arguments.data ? st.calls[i].arguments.data : "{}";
            printf("\n\033[36m[Calling tool %s]...\033[0m\n", tname);
            fflush(stdout);

            char *result_json = tools_execute(tname, targs, cfg->auto_approve, &read_tracker);
            sb_appendf(&tool_notes, "[Tool: %s]\n", tname);

            JsonValue *tmsg = json_new_object();
            json_object_set(tmsg, "role", json_new_string("tool"));
            json_object_set(tmsg, "tool_call_id", json_new_string(st.calls[i].id));
            json_object_set(tmsg, "content", json_new_string(result_json ? result_json : "{\"error\":\"tool failed\"}"));
            json_array_push(api_messages, tmsg);
            free(result_json);
        }

        stream_turn_free(&st);
    }

    free(last_sig);
    read_tracker_free(&read_tracker);
    json_free(tool_schemas);
    json_free(api_messages);
    free(url);

    if (ok) {
        if (tool_notes.len > 0) {
            StrBuf combined;
            sb_init(&combined);
            sb_append_n(&combined, tool_notes.data, tool_notes.len);
            if (full_reply.len > 0) {
                sb_append_char(&combined, '\n');
                sb_append_n(&combined, full_reply.data, full_reply.len);
            }
            *out_assistant_text = sb_take(&combined);
            sb_free(&full_reply);
        } else {
            *out_assistant_text = sb_take(&full_reply);
        }
    } else {
        sb_free(&full_reply);
    }
    sb_free(&tool_notes);
    return ok;
}
