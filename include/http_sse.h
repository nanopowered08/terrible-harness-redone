#ifndef ASKGPT_HTTP_SSE_H
#define ASKGPT_HTTP_SSE_H

#include <stdbool.h>
#include <stddef.h>

typedef void (*SseDataCb)(const char *json_text, size_t len, void *ctx);
/* Return true to abort the HTTP stream immediately. */
typedef bool (*StreamKeyCb)(int ch, void *ctx);

typedef struct {
    long http_status;
    bool aborted;
    bool saw_sse;
    char *raw_body;      /* Captured if non-SSE or HTTP >= 400 */
    char *curl_error;
} HttpSseResult;

void http_sse_result_free(HttpSseResult *res);

bool http_post_sse(const char *url,
                   const char *api_key,
                   const char *json_body,
                   SseDataCb on_data,
                   StreamKeyCb on_key,
                   void *ctx,
                   HttpSseResult *res);

#endif /* ASKGPT_HTTP_SSE_H */
