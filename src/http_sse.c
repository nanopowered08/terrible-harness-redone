#include "http_sse.h"
#include "strbuf.h"

#include <curl/curl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t g_sigint_aborted = 0;

static void handle_sigint(int sig) {
    (void)sig;
    g_sigint_aborted = 1;
}

typedef struct {
    StrBuf line_buf;
    StrBuf raw_buf;
    SseDataCb on_data;
    void *ctx;
    bool saw_sse;
    bool aborted;
} SseWriteState;

static void dispatch_line(SseWriteState *st, const char *line, size_t len) {
    if (len > 0 && line[len - 1] == '\r') len--;
    if (len == 0) return;
    if (len >= 5 && memcmp(line, "data:", 5) == 0) {
        st->saw_sse = true;
        const char *p = line + 5;
        size_t plen = len - 5;
        if (plen > 0 && *p == ' ') {
            p++;
            plen--;
        }
        if (plen == 6 && memcmp(p, "[DONE]", 6) == 0) {
            return;
        }
        if (plen > 0 && st->on_data) {
            st->on_data(p, plen, st->ctx);
        }
    }
}

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    size_t total = size * nmemb;
    SseWriteState *st = (SseWriteState *)userdata;
    if (st->aborted || g_sigint_aborted) return 0;

    if (st->raw_buf.len < 65536) {
        size_t room = 65536 - st->raw_buf.len;
        size_t take = total < room ? total : room;
        sb_append_n(&st->raw_buf, ptr, take);
    }

    sb_append_n(&st->line_buf, ptr, total);
    while (st->line_buf.len > 0) {
        char *nl = memchr(st->line_buf.data, '\n', st->line_buf.len);
        if (!nl) break;
        size_t line_len = (size_t)(nl - st->line_buf.data);
        dispatch_line(st, st->line_buf.data, line_len);
        size_t rem = st->line_buf.len - (line_len + 1);
        if (rem > 0) {
            memmove(st->line_buf.data, nl + 1, rem);
        }
        st->line_buf.len = rem;
        st->line_buf.data[rem] = '\0';
    }
    return total;
}

void http_sse_result_free(HttpSseResult *res) {
    if (!res) return;
    free(res->raw_body);
    free(res->curl_error);
    memset(res, 0, sizeof(*res));
}

bool http_post_sse(const char *url,
                   const char *api_key,
                   const char *json_body,
                   SseDataCb on_data,
                   StreamKeyCb on_key,
                   void *ctx,
                   HttpSseResult *res) {
    memset(res, 0, sizeof(*res));
    if (!url || !json_body) {
        res->curl_error = xstrdup("Invalid URL or payload");
        return false;
    }

    CURLM *multi = curl_multi_init();
    CURL *easy = curl_easy_init();
    if (!multi || !easy) {
        if (easy) curl_easy_cleanup(easy);
        if (multi) curl_multi_cleanup(multi);
        res->curl_error = xstrdup("Failed to initialize libcurl");
        return false;
    }

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Accept: text/event-stream, application/json");
    if (api_key && api_key[0] != '\0') {
        StrBuf auth;
        sb_init(&auth);
        sb_appendf(&auth, "Authorization: Bearer %s", api_key);
        char *auth_hdr = sb_take(&auth);
        if (auth_hdr) {
            headers = curl_slist_append(headers, auth_hdr);
            free(auth_hdr);
        }
    }

    SseWriteState st = {
        .on_data = on_data,
        .ctx = ctx,
        .saw_sse = false,
        .aborted = false
    };
    sb_init(&st.line_buf);
    sb_init(&st.raw_buf);

    char errbuf[CURL_ERROR_SIZE];
    errbuf[0] = '\0';

    curl_easy_setopt(easy, CURLOPT_URL, url);
    curl_easy_setopt(easy, CURLOPT_POST, 1L);
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(easy, CURLOPT_POSTFIELDS, json_body);
    curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE, (long)strlen(json_body));
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &st);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_DNS_SERVERS, "1.1.1.1,8.8.8.8");

    curl_multi_add_handle(multi, easy);

    /* Raw TTY setup for Ctrl+T / Ctrl+C during streaming */
    bool raw_tty = false;
    struct termios saved_termios;
    if (on_key && isatty(STDIN_FILENO)) {
        if (tcgetattr(STDIN_FILENO, &saved_termios) == 0) {
            struct termios raw = saved_termios;
            raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
            raw.c_cc[VMIN] = 0;
            raw.c_cc[VTIME] = 0;
            if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) {
                raw_tty = true;
            }
        }
    }

    g_sigint_aborted = 0;
    struct sigaction sa_new, sa_old;
    memset(&sa_new, 0, sizeof(sa_new));
    sa_new.sa_handler = handle_sigint;
    sigemptyset(&sa_new.sa_mask);
    sigaction(SIGINT, &sa_new, &sa_old);

    int still_running = 1;
    CURLcode easy_rc = CURLE_OK;

    while (still_running) {
        CURLMcode mc = curl_multi_perform(multi, &still_running);
        if (mc != CURLM_OK) {
            res->curl_error = xstrdup(curl_multi_strerror(mc));
            break;
        }
        if (g_sigint_aborted) {
            st.aborted = true;
            break;
        }
        if (!still_running) break;

        struct curl_waitfd extra = {
            .fd = STDIN_FILENO,
            .events = CURL_WAIT_POLLIN,
            .revents = 0
        };
        int numfds = 0;
        if (raw_tty) {
            mc = curl_multi_poll(multi, &extra, 1, 50, &numfds);
        } else {
            mc = curl_multi_poll(multi, NULL, 0, 50, &numfds);
        }
        if (mc != CURLM_OK) {
            res->curl_error = xstrdup(curl_multi_strerror(mc));
            break;
        }

        if (raw_tty && (extra.revents & CURL_WAIT_POLLIN)) {
            unsigned char ch = 0;
            while (read(STDIN_FILENO, &ch, 1) == 1) {
                if (on_key((int)ch, ctx)) {
                    st.aborted = true;
                    break;
                }
            }
            if (st.aborted) break;
        }
    }

    if (raw_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &saved_termios);
    }
    sigaction(SIGINT, &sa_old, NULL);

    if (!st.aborted && st.line_buf.len > 0) {
        dispatch_line(&st, st.line_buf.data, st.line_buf.len);
    }

    int msgs_left = 0;
    CURLMsg *msg;
    while ((msg = curl_multi_info_read(multi, &msgs_left)) != NULL) {
        if (msg->msg == CURLMSG_DONE) {
            easy_rc = msg->data.result;
        }
    }

    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &res->http_status);
    res->aborted = st.aborted || g_sigint_aborted;
    res->saw_sse = st.saw_sse;
    if (!res->saw_sse || res->http_status >= 400) {
        res->raw_body = sb_take(&st.raw_buf);
    } else {
        sb_free(&st.raw_buf);
    }

    if (!res->aborted && !res->curl_error && easy_rc != CURLE_OK) {
        res->curl_error = xstrdup(errbuf[0] ? errbuf : curl_easy_strerror(easy_rc));
    }

    sb_free(&st.line_buf);
    curl_multi_remove_handle(multi, easy);
    curl_easy_cleanup(easy);
    curl_multi_cleanup(multi);
    curl_slist_free_all(headers);

    return !res->aborted && res->curl_error == NULL && res->http_status >= 200 && res->http_status < 300;
}
