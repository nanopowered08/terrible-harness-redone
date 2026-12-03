#include "attachments.h"
#include "config.h"
#include "json.h"
#include "openai.h"
#include "reasoning.h"
#include "strbuf.h"
#include "tools.h"

#include <arpa/inet.h>
#include <assert.h>
#include <curl/curl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn) do { \
    printf("  [TEST] %s... ", #fn); \
    fflush(stdout); \
    fn(); \
    tests_run++; \
    printf("PASS\n"); \
} while (0)

static void test_strbuf(void) {
    StrBuf sb;
    sb_init(&sb);
    sb_append(&sb, "hello");
    sb_append_char(&sb, ' ');
    sb_appendf(&sb, "world %d", 42);
    char *s = sb_take(&sb);
    assert(strcmp(s, "hello world 42") == 0);
    free(s);
    sb_free(&sb);
}

static void test_json_roundtrip(void) {
    char err[128];
    const char *src =
        "{\"name\":\"askgpt\",\"ok\":true,\"n\":123,\"f\":3.5,"
        "\"arr\":[1,null,false,\"\\u0041\\uD83D\\uDE00\"]}";
    JsonValue *v = json_parse(src, err, sizeof(err));
    assert(v != NULL);
    assert(v->type == JSON_OBJECT);
    assert(strcmp(json_object_get_string(v, "name"), "askgpt") == 0);
    assert(json_object_get_bool(v, "ok", false) == true);
    assert(json_object_get_number(v, "n", 0) == 123.0);

    JsonValue *arr = json_object_get(v, "arr");
    assert(arr && arr->type == JSON_ARRAY && arr->u.array.count == 4);
    assert(arr->u.array.items[3]->type == JSON_STRING);
    assert(strcmp(arr->u.array.items[3]->u.string.ptr, "A\xF0\x9F\x98\x80") == 0);

    char *out = json_stringify(v, false);
    assert(out != NULL);
    JsonValue *v2 = json_parse(out, err, sizeof(err));
    assert(v2 != NULL);
    assert(json_object_remove(v2, "ok") == true);
    assert(json_object_get(v2, "ok") == NULL);

    free(out);
    json_free(v);
    json_free(v2);

    /* Invalid JSON should fail cleanly without leaks */
    JsonValue *bad = json_parse("{\"a\":[1,2,}", err, sizeof(err));
    assert(bad == NULL);
    assert(err[0] != '\0');
}

typedef struct {
    StrBuf thought;
    int starts;
    int ends;
} ThinkCap;

static void cap_start(void *ctx) { ((ThinkCap *)ctx)->starts++; }
static void cap_end(void *ctx) { ((ThinkCap *)ctx)->ends++; }
static void cap_chunk(const char *c, size_t l, void *ctx) {
    sb_append_n(&((ThinkCap *)ctx)->thought, c, l);
}

static void test_think_filter(void) {
    ThinkCap cap;
    sb_init(&cap.thought);
    cap.starts = 0;
    cap.ends = 0;

    InlineThinkFilter f;
    think_filter_init(&f, cap_chunk, cap_start, cap_end, &cap);

    const char *chunks[] = {
        "Hi <thi",
        "nk>sec",
        "ret</th",
        "ink> bye <3"
    };
    StrBuf visible;
    sb_init(&visible);
    for (size_t i = 0; i < 4; i++) {
        size_t olen = 0;
        char *out = think_filter_process(&f, chunks[i], strlen(chunks[i]), &olen);
        sb_append_n(&visible, out, olen);
        free(out);
    }
    size_t flen = 0;
    char *left = think_filter_flush(&f, &flen);
    sb_append_n(&visible, left, flen);
    free(left);

    assert(strcmp(visible.data, "Hi  bye <3") == 0);
    assert(strcmp(cap.thought.data, "secret") == 0);
    assert(cap.starts == 1);
    assert(cap.ends == 1);

    sb_free(&visible);
    sb_free(&cap.thought);
    think_filter_free(&f);
}

static void test_attachments(void) {
    const unsigned char png_hdr[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    assert(strcmp(sniff_image_mime(png_hdr, sizeof(png_hdr)), "image/png") == 0);
    char *b64 = base64_encode((const unsigned char *)"hi!", 3);
    assert(strcmp(b64, "aGkh") == 0);
    free(b64);

    char tmp_path[] = "/tmp/askgpt_att_XXXXXX";
    int fd = mkstemp(tmp_path);
    assert(fd >= 0);
    const char *body = "hello from file";
    ssize_t wr = write(fd, body, strlen(body));
    assert(wr == (ssize_t)strlen(body));
    close(fd);

    StrBuf in;
    sb_init(&in);
    sb_appendf(&in, "Read this /file=\"%s\" please", tmp_path);

    ParsedAttachments att;
    char err[256];
    assert(parse_attachments(in.data, &att, err, sizeof(err)) == true);
    assert(strstr(att.text, "Read this  please") != NULL);
    assert(strstr(att.text, "hello from file") != NULL);

    parsed_attachments_free(&att);
    sb_free(&in);
    unlink(tmp_path);
}

static void test_tools_guard_and_exec(void) {
    char tmp_dir[] = "/tmp/askgpt_tool_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    StrBuf fpath;
    sb_init(&fpath);
    sb_appendf(&fpath, "%s/sample.txt", tmp_dir);

    FILE *f = fopen(fpath.data, "w");
    assert(f != NULL);
    fputs("line1\nline2\nline3\n", f);
    fclose(f);

    ReadTracker rt;
    read_tracker_init(&rt);

    /* Overwrite before reading must be blocked */
    StrBuf wargs;
    sb_init(&wargs);
    sb_appendf(&wargs, "{\"filePath\":\"%s\",\"content\":\"new\"}", fpath.data);
    char *wres1 = tools_execute("write_file", wargs.data, true, &rt);
    assert(strstr(wres1, "\"success\":false") != NULL);
    free(wres1);

    /* Read lines 2..3 */
    StrBuf rargs;
    sb_init(&rargs);
    sb_appendf(&rargs, "{\"filePath\":\"%s\",\"startLine\":2,\"endLine\":3}", fpath.data);
    char *rres = tools_execute("read_file", rargs.data, true, &rt);
    assert(strstr(rres, "\"success\":true") != NULL);
    assert(strstr(rres, "line2") != NULL);
    assert(strstr(rres, "line1") == NULL);
    free(rres);

    /* Overwrite after reading succeeds */
    char *wres2 = tools_execute("write_file", wargs.data, true, &rt);
    assert(strstr(wres2, "\"success\":true") != NULL);
    free(wres2);

    /* execute_command */
    char *bres = tools_execute("execute_command", "{\"command\":\"echo tool_ok\"}", true, &rt);
    assert(strstr(bres, "\"exitCode\":0") != NULL);
    assert(strstr(bres, "tool_ok") != NULL);
    free(bres);

    read_tracker_free(&rt);
    sb_free(&rargs);
    sb_free(&wargs);
    unlink(fpath.data);
    sb_free(&fpath);
    rmdir(tmp_dir);
}

static void test_sse_tool_accum(void) {
    ReasoningManager rm;
    reasoning_init(&rm, false, "test-model");

    StreamTurnState st;
    stream_turn_init(&st, &rm);

    const char *c1 = "{\"choices\":[{\"delta\":{\"reasoning\":\"hmm \",\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"function\":{\"name\":\"read_file\",\"arguments\":\"{\\\"filePath\\\":\"}}]}}]}";
    const char *c2 = "{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"\\\"a.txt\\\"}\"}}]},\"finish_reason\":\"tool_calls\"}]}";
    openai_process_sse_json(c1, strlen(c1), &st);
    openai_process_sse_json(c2, strlen(c2), &st);

    assert(st.call_count == 1);
    assert(strcmp(st.calls[0].id, "call_1") == 0);
    assert(strcmp(st.calls[0].name, "read_file") == 0);
    assert(strcmp(st.calls[0].arguments.data, "{\"filePath\":\"a.txt\"}") == 0);
    assert(strcmp(st.finish_reason, "tool_calls") == 0);

    stream_turn_free(&st);
    reasoning_free(&rm);
}

static void test_sse_thought_signature(void) {
    StreamTurnState st;
    stream_turn_init(&st, NULL);

    const char *c1 = "{\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_g\","
                     "\"function\":{\"name\":\"list_files\",\"arguments\":\"{}\"},"
                     "\"extra_content\":{\"google\":{\"thought_signature\":\"sigABC\"}}},"
                     "{\"index\":1,\"id\":\"call_h\",\"function\":{\"name\":\"read_file\","
                     "\"arguments\":\"{}\"}}]}}]}";
    openai_process_sse_json(c1, strlen(c1), &st);

    assert(st.call_count == 2);
    assert(st.calls[0].thought_signature != NULL);
    assert(strcmp(st.calls[0].thought_signature, "sigABC") == 0);
    assert(st.calls[1].thought_signature == NULL);

    stream_turn_free(&st);
}

static void drain_http_request(int cfd) {
    char buf[4096];
    StrBuf req;
    sb_init(&req);
    for (;;) {
        ssize_t n = recv(cfd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        sb_append_n(&req, buf, (size_t)n);
        char *hdr_end = strstr(req.data, "\r\n\r\n");
        if (hdr_end) {
            size_t hdr_len = (size_t)(hdr_end - req.data) + 4;
            size_t content_len = 0;
            const char *cl = strstr(req.data, "Content-Length:");
            if (!cl) cl = strstr(req.data, "content-length:");
            if (cl) content_len = (size_t)strtoul(cl + 15, NULL, 10);
            if (req.len >= hdr_len + content_len) break;
        }
    }
    sb_free(&req);
}

static void test_e2e_mock_sse_server(void) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    assert(srv >= 0);
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(srv, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    assert(listen(srv, 4) == 0);

    socklen_t alen = sizeof(addr);
    assert(getsockname(srv, (struct sockaddr *)&addr, &alen) == 0);
    unsigned port = ntohs(addr.sin_port);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        /* Child mock server: 2 requests (step 1 tool call, step 2 final text) */
        for (int req_no = 0; req_no < 2; req_no++) {
            int cfd = accept(srv, NULL, NULL);
            if (cfd < 0) _exit(1);
            drain_http_request(cfd);

            const char *resp = (req_no == 0)
                ? "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
                  "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_abc\",\"function\":{\"name\":\"execute_command\",\"arguments\":\"{\\\"command\\\":\\\"echo mock_ran\\\"}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\n"
                  "data: [DONE]\n\n"
                : "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
                  "data: {\"choices\":[{\"delta\":{\"content\":\"All done!\"}}]}\n\n"
                  "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
                  "data: [DONE]\n\n";
            size_t rlen = strlen(resp);
            size_t sent = 0;
            while (sent < rlen) {
                ssize_t w = send(cfd, resp + sent, rlen - sent, 0);
                if (w <= 0) break;
                sent += (size_t)w;
            }
            close(cfd);
        }
        close(srv);
        _exit(0);
    }
    close(srv);

    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/v1", port);

    AskGptConfig cfg = {
        .provider = "custom",
        .model = "mock-model",
        .api_key = "test-key",
        .base_url = url,
        .thinking_visible = false,
        .auto_approve = true,
        .max_steps = 10,
        .provider_options = NULL,
        .loaded_path = NULL
    };

    ReasoningManager rm;
    reasoning_init(&rm, false, "mock-model");

    char *reply = NULL;
    bool aborted = false;
    char err[256];
    bool ok = openai_run_turn(&cfg, NULL, "run echo", NULL, 0, "sys", true, &rm, &reply, &aborted, err, sizeof(err));
    assert(ok == true);
    assert(aborted == false);
    assert(reply != NULL);
    assert(strstr(reply, "[Tool: execute_command]") != NULL);
    assert(strstr(reply, "All done!") != NULL);

    free(reply);
    reasoning_free(&rm);

    int status = 0;
    waitpid(pid, &status, 0);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void test_provider_presets(void) {
    assert(config_is_known_preset("groq") == true);
    assert(config_is_known_preset("openai") == true);
    assert(config_is_known_preset("openrouter") == true);
    assert(config_is_known_preset("ollama") == true);
    assert(config_is_known_preset("custom") == true);
    assert(config_is_known_preset("unknown") == false);

    assert(strcmp(default_base_url_for_provider("groq"), "https://api.groq.com/openai/v1") == 0);
    assert(strcmp(default_base_url_for_provider("openai"), "https://api.openai.com/v1") == 0);
    assert(strcmp(default_base_url_for_provider("openrouter"), "https://openrouter.ai/api/v1") == 0);
    assert(strcmp(default_base_url_for_provider("ollama"), "http://localhost:11434/v1") == 0);

    assert(strcmp(preset_env_var_for_provider("groq"), "GROQ_API_KEY") == 0);
    assert(strcmp(preset_env_var_for_provider("openai"), "OPENAI_API_KEY") == 0);
    assert(strcmp(preset_env_var_for_provider("openrouter"), "OPENROUTER_API_KEY") == 0);
    assert(preset_env_var_for_provider("ollama") == NULL);

    /* Isolate HOME/TERRIBLE_HARNESS_HOME and provider env vars for config_load tests */
    char tmp_home[] = "/tmp/askgpt_home_XXXXXX";
    assert(mkdtemp(tmp_home) != NULL);
    setenv("HOME", tmp_home, 1);
    setenv("TERRIBLE_HARNESS_HOME", tmp_home, 1);
    unsetenv("GROQ_API_KEY");
    unsetenv("OPENAI_API_KEY");
    unsetenv("OPENROUTER_API_KEY");
    unsetenv("ASKGPT_API_KEY");
    unsetenv("ASKGPT_BASE_URL");
    unsetenv("OPENAI_BASE_URL");
    unsetenv("OLLAMA_HOST");
    unsetenv("OLLAMA_API_KEY");
    unsetenv("MODEL");

    /* Groq env resolution */
    setenv("GROQ_API_KEY", "gsk_test_123", 1);
    AskGptConfig *cfg = config_load(NULL);
    assert(cfg != NULL);
    assert(strcmp(cfg->provider, "groq") == 0);
    assert(strcmp(cfg->base_url, "https://api.groq.com/openai/v1") == 0);
    assert(strcmp(cfg->api_key, "gsk_test_123") == 0);
    assert(strcmp(cfg->model, "openai/gpt-oss-120b") == 0);

    /* Switching via -p ollama clears groq key and resolves localhost/v1 */
    assert(config_apply_cli_overrides(cfg, "ollama", NULL, NULL, false, false));
    assert(strcmp(cfg->provider, "ollama") == 0);
    assert(strcmp(cfg->base_url, "http://localhost:11434/v1") == 0);
    assert(cfg->api_key == NULL);
    assert(strcmp(cfg->model, "llama3.2") == 0);
    config_free(cfg);
    unsetenv("GROQ_API_KEY");

    /* OpenRouter env resolution */
    setenv("OPENROUTER_API_KEY", "sk-or-test", 1);
    cfg = config_load(NULL);
    assert(cfg != NULL);
    assert(strcmp(cfg->provider, "openrouter") == 0);
    assert(strcmp(cfg->base_url, "https://openrouter.ai/api/v1") == 0);
    assert(strcmp(cfg->api_key, "sk-or-test") == 0);
    config_free(cfg);
    unsetenv("OPENROUTER_API_KEY");

    /* OpenAI env resolution */
    setenv("OPENAI_API_KEY", "sk-openai-test", 1);
    cfg = config_load(NULL);
    assert(cfg != NULL);
    assert(strcmp(cfg->provider, "openai") == 0);
    assert(strcmp(cfg->base_url, "https://api.openai.com/v1") == 0);
    assert(strcmp(cfg->api_key, "sk-openai-test") == 0);
    config_free(cfg);
    unsetenv("OPENAI_API_KEY");

    /* Ollama env resolution (appends /v1 and leaves api_key NULL) */
    setenv("OLLAMA_HOST", "http://127.0.0.1:11434", 1);
    cfg = config_load(NULL);
    assert(cfg != NULL);
    assert(strcmp(cfg->provider, "ollama") == 0);
    assert(strcmp(cfg->base_url, "http://127.0.0.1:11434/v1") == 0);
    assert(cfg->api_key == NULL);
    config_free(cfg);
    unsetenv("OLLAMA_HOST");

    /* Custom env resolution */
    setenv("ASKGPT_BASE_URL", "http://127.0.0.1:8080/v1/", 1);
    setenv("ASKGPT_API_KEY", "custom-secret", 1);
    cfg = config_load(NULL);
    assert(cfg != NULL);
    assert(strcmp(cfg->provider, "custom") == 0);
    assert(strcmp(cfg->base_url, "http://127.0.0.1:8080/v1") == 0);
    assert(strcmp(cfg->api_key, "custom-secret") == 0);
    config_free(cfg);
    unsetenv("ASKGPT_BASE_URL");
    unsetenv("ASKGPT_API_KEY");

    rmdir(tmp_home);
}

static void test_ollama_no_auth_header(void) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    assert(srv >= 0);
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(srv, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    assert(listen(srv, 4) == 0);

    socklen_t alen = sizeof(addr);
    assert(getsockname(srv, (struct sockaddr *)&addr, &alen) == 0);
    unsigned port = ntohs(addr.sin_port);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        int cfd = accept(srv, NULL, NULL);
        if (cfd < 0) _exit(1);

        char buf[4096];
        StrBuf req;
        sb_init(&req);
        for (;;) {
            ssize_t n = recv(cfd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            sb_append_n(&req, buf, (size_t)n);
            char *hdr_end = strstr(req.data, "\r\n\r\n");
            if (hdr_end) {
                size_t hdr_len = (size_t)(hdr_end - req.data) + 4;
                size_t content_len = 0;
                const char *cl = strstr(req.data, "Content-Length:");
                if (!cl) cl = strstr(req.data, "content-length:");
                if (cl) content_len = (size_t)strtoul(cl + 15, NULL, 10);
                if (req.len >= hdr_len + content_len) break;
            }
        }

        /* Must NOT contain any Authorization header when api_key is NULL */
        int bad = (strstr(req.data, "Authorization:") != NULL ||
                   strstr(req.data, "authorization:") != NULL) ? 1 : 0;
        sb_free(&req);

        const char *resp = bad
            ? "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nUnexpected Authorization header"
            : "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
              "data: {\"choices\":[{\"delta\":{\"content\":\"Ollama OK\"}}]}\n\n"
              "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
              "data: [DONE]\n\n";
        size_t rlen = strlen(resp);
        size_t sent = 0;
        while (sent < rlen) {
            ssize_t w = send(cfd, resp + sent, rlen - sent, 0);
            if (w <= 0) break;
            sent += (size_t)w;
        }
        close(cfd);
        close(srv);
        _exit(bad);
    }
    close(srv);

    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/v1", port);

    AskGptConfig cfg = {
        .provider = "ollama",
        .model = "llama3.2",
        .api_key = NULL,
        .base_url = url,
        .thinking_visible = false,
        .auto_approve = true,
        .max_steps = 5,
        .provider_options = NULL,
        .loaded_path = NULL
    };

    ReasoningManager rm;
    reasoning_init(&rm, false, "llama3.2");

    char *reply = NULL;
    bool aborted = false;
    char err[256];
    bool ok = openai_run_turn(&cfg, NULL, "hi", NULL, 0, NULL, false, &rm, &reply, &aborted, err, sizeof(err));
    assert(ok == true);
    assert(aborted == false);
    assert(reply != NULL && strcmp(reply, "Ollama OK") == 0);

    free(reply);
    reasoning_free(&rm);

    int status = 0;
    waitpid(pid, &status, 0);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(void) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    printf("Running askgpt-c tests:\n");
    RUN_TEST(test_strbuf);
    RUN_TEST(test_json_roundtrip);
    RUN_TEST(test_think_filter);
    RUN_TEST(test_attachments);
    RUN_TEST(test_tools_guard_and_exec);
    RUN_TEST(test_sse_tool_accum);
    RUN_TEST(test_sse_thought_signature);
    RUN_TEST(test_e2e_mock_sse_server);
    RUN_TEST(test_provider_presets);
    RUN_TEST(test_ollama_no_auth_header);
    printf("All %d tests passed!\n", tests_run);
    curl_global_cleanup();
    return 0;
}
