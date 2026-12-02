#ifndef ASKGPT_STRBUF_H
#define ASKGPT_STRBUF_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

void sb_init(StrBuf *sb);
void sb_free(StrBuf *sb);
void sb_clear(StrBuf *sb);
bool sb_reserve(StrBuf *sb, size_t extra);
bool sb_append_n(StrBuf *sb, const char *s, size_t n);
bool sb_append(StrBuf *sb, const char *s);
bool sb_append_char(StrBuf *sb, char c);
bool sb_appendf(StrBuf *sb, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
char *sb_take(StrBuf *sb);

char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);

#endif /* ASKGPT_STRBUF_H */
