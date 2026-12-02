#include "json.h"
#include "strbuf.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define JSON_MAX_DEPTH 256

static JsonValue *alloc_val(JsonType type) {
    JsonValue *v = calloc(1, sizeof(JsonValue));
    if (v) v->type = type;
    return v;
}

JsonValue *json_new_null(void) {
    return alloc_val(JSON_NULL);
}

JsonValue *json_new_bool(bool b) {
    JsonValue *v = alloc_val(JSON_BOOL);
    if (v) v->u.boolean = b;
    return v;
}

JsonValue *json_new_number(double n) {
    JsonValue *v = alloc_val(JSON_NUMBER);
    if (v) v->u.number = n;
    return v;
}

JsonValue *json_new_string_n(const char *s, size_t len) {
    JsonValue *v = alloc_val(JSON_STRING);
    if (!v) return NULL;
    v->u.string.ptr = malloc(len + 1);
    if (!v->u.string.ptr) {
        free(v);
        return NULL;
    }
    if (len > 0 && s) memcpy(v->u.string.ptr, s, len);
    v->u.string.ptr[len] = '\0';
    v->u.string.len = len;
    return v;
}

JsonValue *json_new_string(const char *s) {
    if (!s) return json_new_null();
    return json_new_string_n(s, strlen(s));
}

JsonValue *json_new_array(void) {
    return alloc_val(JSON_ARRAY);
}

JsonValue *json_new_object(void) {
    return alloc_val(JSON_OBJECT);
}

JsonValue *json_clone(const JsonValue *v) {
    if (!v) return NULL;
    switch (v->type) {
    case JSON_NULL:
        return json_new_null();
    case JSON_BOOL:
        return json_new_bool(v->u.boolean);
    case JSON_NUMBER:
        return json_new_number(v->u.number);
    case JSON_STRING:
        return json_new_string_n(v->u.string.ptr, v->u.string.len);
    case JSON_ARRAY: {
        JsonValue *arr = json_new_array();
        if (!arr) return NULL;
        for (size_t i = 0; i < v->u.array.count; i++) {
            JsonValue *c = json_clone(v->u.array.items[i]);
            if (!c || !json_array_push(arr, c)) {
                json_free(c);
                json_free(arr);
                return NULL;
            }
        }
        return arr;
    }
    case JSON_OBJECT: {
        JsonValue *obj = json_new_object();
        if (!obj) return NULL;
        for (size_t i = 0; i < v->u.object.count; i++) {
            JsonValue *c = json_clone(v->u.object.pairs[i].value);
            if (!c || !json_object_set(obj, v->u.object.pairs[i].key, c)) {
                json_free(c);
                json_free(obj);
                return NULL;
            }
        }
        return obj;
    }
    }
    return NULL;
}

void json_free(JsonValue *v) {
    if (!v) return;
    switch (v->type) {
    case JSON_NULL:
    case JSON_BOOL:
    case JSON_NUMBER:
        break;
    case JSON_STRING:
        free(v->u.string.ptr);
        break;
    case JSON_ARRAY:
        for (size_t i = 0; i < v->u.array.count; i++) {
            json_free(v->u.array.items[i]);
        }
        free(v->u.array.items);
        break;
    case JSON_OBJECT:
        for (size_t i = 0; i < v->u.object.count; i++) {
            free(v->u.object.pairs[i].key);
            json_free(v->u.object.pairs[i].value);
        }
        free(v->u.object.pairs);
        break;
    }
    free(v);
}

bool json_array_push(JsonValue *arr, JsonValue *item) {
    if (!arr || arr->type != JSON_ARRAY || !item) return false;
    if (arr->u.array.count == arr->u.array.cap) {
        size_t next = arr->u.array.cap ? arr->u.array.cap * 2 : 8;
        JsonValue **p = realloc(arr->u.array.items, next * sizeof(JsonValue *));
        if (!p) return false;
        arr->u.array.items = p;
        arr->u.array.cap = next;
    }
    arr->u.array.items[arr->u.array.count++] = item;
    return true;
}

bool json_object_set(JsonValue *obj, const char *key, JsonValue *val) {
    if (!obj || obj->type != JSON_OBJECT || !key || !val) return false;
    for (size_t i = 0; i < obj->u.object.count; i++) {
        if (strcmp(obj->u.object.pairs[i].key, key) == 0) {
            if (obj->u.object.pairs[i].value != val) {
                json_free(obj->u.object.pairs[i].value);
                obj->u.object.pairs[i].value = val;
            }
            return true;
        }
    }
    if (obj->u.object.count == obj->u.object.cap) {
        size_t next = obj->u.object.cap ? obj->u.object.cap * 2 : 8;
        JsonPair *p = realloc(obj->u.object.pairs, next * sizeof(JsonPair));
        if (!p) return false;
        obj->u.object.pairs = p;
        obj->u.object.cap = next;
    }
    char *kcopy = xstrdup(key);
    if (!kcopy) return false;
    obj->u.object.pairs[obj->u.object.count].key = kcopy;
    obj->u.object.pairs[obj->u.object.count].value = val;
    obj->u.object.count++;
    return true;
}

JsonValue *json_object_get(const JsonValue *obj, const char *key) {
    if (!obj || obj->type != JSON_OBJECT || !key) return NULL;
    for (size_t i = 0; i < obj->u.object.count; i++) {
        if (strcmp(obj->u.object.pairs[i].key, key) == 0) {
            return obj->u.object.pairs[i].value;
        }
    }
    return NULL;
}

const char *json_object_get_string(const JsonValue *obj, const char *key) {
    JsonValue *v = json_object_get(obj, key);
    if (v && v->type == JSON_STRING) return v->u.string.ptr;
    return NULL;
}

bool json_object_get_bool(const JsonValue *obj, const char *key, bool fallback) {
    JsonValue *v = json_object_get(obj, key);
    if (v && v->type == JSON_BOOL) return v->u.boolean;
    return fallback;
}

double json_object_get_number(const JsonValue *obj, const char *key, double fallback) {
    JsonValue *v = json_object_get(obj, key);
    if (v && v->type == JSON_NUMBER) return v->u.number;
    return fallback;
}

bool json_object_remove(JsonValue *obj, const char *key) {
    if (!obj || obj->type != JSON_OBJECT || !key) return false;
    for (size_t i = 0; i < obj->u.object.count; i++) {
        if (strcmp(obj->u.object.pairs[i].key, key) == 0) {
            free(obj->u.object.pairs[i].key);
            json_free(obj->u.object.pairs[i].value);
            for (size_t j = i + 1; j < obj->u.object.count; j++) {
                obj->u.object.pairs[j - 1] = obj->u.object.pairs[j];
            }
            obj->u.object.count--;
            return true;
        }
    }
    return false;
}

/* --- Recursive-descent RFC 8259 parser --- */

typedef struct {
    const char *p;
    const char *start;
    char *errbuf;
    size_t errbuf_sz;
    int depth;
} Parser;

static void set_err(Parser *ps, const char *msg) {
    if (!ps->errbuf || ps->errbuf_sz == 0) return;
    if (ps->errbuf[0] != '\0') return;
    size_t pos = (size_t)(ps->p - ps->start);
    snprintf(ps->errbuf, ps->errbuf_sz, "%s at byte %zu", msg, pos);
}

static void skip_ws(Parser *ps) {
    while (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r') {
        ps->p++;
    }
}

static bool hex_val(char c, unsigned *out) {
    if (c >= '0' && c <= '9') { *out = (unsigned)(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { *out = (unsigned)(c - 'a' + 10); return true; }
    if (c >= 'A' && c <= 'F') { *out = (unsigned)(c - 'A' + 10); return true; }
    return false;
}

static bool parse_hex4(Parser *ps, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned d = 0;
        if (!hex_val(ps->p[i], &d)) return false;
        v = (v << 4) | d;
    }
    ps->p += 4;
    *out = v;
    return true;
}

static bool append_utf8(StrBuf *sb, uint32_t cp) {
    if (cp <= 0x7F) {
        return sb_append_char(sb, (char)cp);
    } else if (cp <= 0x7FF) {
        char buf[2] = {
            (char)(0xC0 | (cp >> 6)),
            (char)(0x80 | (cp & 0x3F))
        };
        return sb_append_n(sb, buf, 2);
    } else if (cp <= 0xFFFF) {
        char buf[3] = {
            (char)(0xE0 | (cp >> 12)),
            (char)(0x80 | ((cp >> 6) & 0x3F)),
            (char)(0x80 | (cp & 0x3F))
        };
        return sb_append_n(sb, buf, 3);
    } else if (cp <= 0x10FFFF) {
        char buf[4] = {
            (char)(0xF0 | (cp >> 18)),
            (char)(0x80 | ((cp >> 12) & 0x3F)),
            (char)(0x80 | ((cp >> 6) & 0x3F)),
            (char)(0x80 | (cp & 0x3F))
        };
        return sb_append_n(sb, buf, 4);
    }
    return false;
}

static bool parse_raw_string(Parser *ps, char **out_str, size_t *out_len) {
    if (*ps->p != '"') {
        set_err(ps, "Expected '\"'");
        return false;
    }
    ps->p++;

    StrBuf sb;
    sb_init(&sb);

    while (*ps->p != '\0') {
        unsigned char c = (unsigned char)*ps->p;
        if (c == '"') {
            ps->p++;
            *out_len = sb.len;
            *out_str = sb_take(&sb);
            if (!*out_str) {
                set_err(ps, "Out of memory");
                return false;
            }
            return true;
        }
        if (c < 0x20) {
            sb_free(&sb);
            set_err(ps, "Unescaped control character in string");
            return false;
        }
        if (c == '\\') {
            ps->p++;
            char esc = *ps->p++;
            switch (esc) {
            case '"':  sb_append_char(&sb, '"'); break;
            case '\\': sb_append_char(&sb, '\\'); break;
            case '/':  sb_append_char(&sb, '/'); break;
            case 'b':  sb_append_char(&sb, '\b'); break;
            case 'f':  sb_append_char(&sb, '\f'); break;
            case 'n':  sb_append_char(&sb, '\n'); break;
            case 'r':  sb_append_char(&sb, '\r'); break;
            case 't':  sb_append_char(&sb, '\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!parse_hex4(ps, &cp)) {
                    sb_free(&sb);
                    set_err(ps, "Invalid \\uXXXX escape");
                    return false;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (ps->p[0] == '\\' && ps->p[1] == 'u') {
                        const char *saved = ps->p;
                        ps->p += 2;
                        uint32_t low = 0;
                        if (parse_hex4(ps, &low) && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        } else {
                            ps->p = saved;
                            cp = 0xFFFD;
                        }
                    } else {
                        cp = 0xFFFD;
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                if (!append_utf8(&sb, cp)) {
                    sb_free(&sb);
                    set_err(ps, "Out of memory");
                    return false;
                }
                break;
            }
            default:
                sb_free(&sb);
                set_err(ps, "Invalid escape sequence");
                return false;
            }
        } else {
            if (!sb_append_char(&sb, (char)c)) {
                sb_free(&sb);
                set_err(ps, "Out of memory");
                return false;
            }
            ps->p++;
        }
    }

    sb_free(&sb);
    set_err(ps, "Unterminated string");
    return false;
}

static JsonValue *parse_value(Parser *ps);

static JsonValue *parse_number(Parser *ps) {
    const char *start = ps->p;
    if (*ps->p == '-') ps->p++;
    if (*ps->p == '0') {
        ps->p++;
    } else if (*ps->p >= '1' && *ps->p <= '9') {
        while (*ps->p >= '0' && *ps->p <= '9') ps->p++;
    } else {
        set_err(ps, "Invalid number");
        return NULL;
    }
    if (*ps->p == '.') {
        ps->p++;
        if (*ps->p < '0' || *ps->p > '9') {
            set_err(ps, "Invalid fraction in number");
            return NULL;
        }
        while (*ps->p >= '0' && *ps->p <= '9') ps->p++;
    }
    if (*ps->p == 'e' || *ps->p == 'E') {
        ps->p++;
        if (*ps->p == '+' || *ps->p == '-') ps->p++;
        if (*ps->p < '0' || *ps->p > '9') {
            set_err(ps, "Invalid exponent in number");
            return NULL;
        }
        while (*ps->p >= '0' && *ps->p <= '9') ps->p++;
    }

    size_t len = (size_t)(ps->p - start);
    char *tmp = xstrndup(start, len);
    if (!tmp) {
        set_err(ps, "Out of memory");
        return NULL;
    }
    errno = 0;
    char *endptr = NULL;
    double val = strtod(tmp, &endptr);
    free(tmp);
    if (errno == ERANGE && !isfinite(val)) {
        set_err(ps, "Number out of range");
        return NULL;
    }
    return json_new_number(val);
}

static JsonValue *parse_array(Parser *ps) {
    ps->p++; /* '[' */
    if (++ps->depth > JSON_MAX_DEPTH) {
        set_err(ps, "JSON nesting too deep");
        return NULL;
    }

    JsonValue *arr = json_new_array();
    if (!arr) {
        ps->depth--;
        set_err(ps, "Out of memory");
        return NULL;
    }

    skip_ws(ps);
    if (*ps->p == ']') {
        ps->p++;
        ps->depth--;
        return arr;
    }

    for (;;) {
        skip_ws(ps);
        JsonValue *item = parse_value(ps);
        if (!item) {
            json_free(arr);
            ps->depth--;
            return NULL;
        }
        if (!json_array_push(arr, item)) {
            json_free(item);
            json_free(arr);
            ps->depth--;
            set_err(ps, "Out of memory");
            return NULL;
        }
        skip_ws(ps);
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == ']') {
            ps->p++;
            ps->depth--;
            return arr;
        }
        set_err(ps, "Expected ',' or ']' in array");
        json_free(arr);
        ps->depth--;
        return NULL;
    }
}

static JsonValue *parse_object(Parser *ps) {
    ps->p++; /* '{' */
    if (++ps->depth > JSON_MAX_DEPTH) {
        set_err(ps, "JSON nesting too deep");
        return NULL;
    }

    JsonValue *obj = json_new_object();
    if (!obj) {
        ps->depth--;
        set_err(ps, "Out of memory");
        return NULL;
    }

    skip_ws(ps);
    if (*ps->p == '}') {
        ps->p++;
        ps->depth--;
        return obj;
    }

    for (;;) {
        skip_ws(ps);
        char *key = NULL;
        size_t key_len = 0;
        if (!parse_raw_string(ps, &key, &key_len)) {
            json_free(obj);
            ps->depth--;
            return NULL;
        }
        (void)key_len;
        skip_ws(ps);
        if (*ps->p != ':') {
            free(key);
            json_free(obj);
            ps->depth--;
            set_err(ps, "Expected ':' after object key");
            return NULL;
        }
        ps->p++;
        skip_ws(ps);
        JsonValue *val = parse_value(ps);
        if (!val) {
            free(key);
            json_free(obj);
            ps->depth--;
            return NULL;
        }
        if (!json_object_set(obj, key, val)) {
            free(key);
            json_free(val);
            json_free(obj);
            ps->depth--;
            set_err(ps, "Out of memory");
            return NULL;
        }
        free(key);
        skip_ws(ps);
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == '}') {
            ps->p++;
            ps->depth--;
            return obj;
        }
        set_err(ps, "Expected ',' or '}' in object");
        json_free(obj);
        ps->depth--;
        return NULL;
    }
}

static JsonValue *parse_value(Parser *ps) {
    skip_ws(ps);
    char c = *ps->p;
    if (c == '"') {
        char *s = NULL;
        size_t len = 0;
        if (!parse_raw_string(ps, &s, &len)) return NULL;
        JsonValue *v = alloc_val(JSON_STRING);
        if (!v) {
            free(s);
            set_err(ps, "Out of memory");
            return NULL;
        }
        v->u.string.ptr = s;
        v->u.string.len = len;
        return v;
    }
    if (c == '{') return parse_object(ps);
    if (c == '[') return parse_array(ps);
    if (c == 't' && strncmp(ps->p, "true", 4) == 0) {
        ps->p += 4;
        return json_new_bool(true);
    }
    if (c == 'f' && strncmp(ps->p, "false", 5) == 0) {
        ps->p += 5;
        return json_new_bool(false);
    }
    if (c == 'n' && strncmp(ps->p, "null", 4) == 0) {
        ps->p += 4;
        return json_new_null();
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        return parse_number(ps);
    }
    set_err(ps, "Unexpected token");
    return NULL;
}

JsonValue *json_parse(const char *text, char *errbuf, size_t errbuf_sz) {
    if (errbuf && errbuf_sz > 0) errbuf[0] = '\0';
    if (!text) {
        if (errbuf && errbuf_sz > 0) snprintf(errbuf, errbuf_sz, "NULL input");
        return NULL;
    }
    Parser ps = {
        .p = text,
        .start = text,
        .errbuf = errbuf,
        .errbuf_sz = errbuf_sz,
        .depth = 0
    };
    JsonValue *v = parse_value(&ps);
    if (!v) return NULL;
    skip_ws(&ps);
    if (*ps.p != '\0') {
        set_err(&ps, "Trailing garbage after JSON value");
        json_free(v);
        return NULL;
    }
    return v;
}

JsonValue *json_parse_file(const char *path, char *errbuf, size_t errbuf_sz) {
    if (errbuf && errbuf_sz > 0) errbuf[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errbuf && errbuf_sz > 0) snprintf(errbuf, errbuf_sz, "%s", strerror(errno));
        return NULL;
    }
    StrBuf sb;
    sb_init(&sb);
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (!sb_append_n(&sb, buf, n)) {
            fclose(f);
            sb_free(&sb);
            if (errbuf && errbuf_sz > 0) snprintf(errbuf, errbuf_sz, "Out of memory");
            return NULL;
        }
    }
    fclose(f);
    JsonValue *v = json_parse(sb.data ? sb.data : "", errbuf, errbuf_sz);
    sb_free(&sb);
    return v;
}

/* --- Serializer --- */

static bool append_escaped_str(StrBuf *sb, const char *s, size_t len) {
    if (!sb_append_char(sb, '"')) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"':  if (!sb_append(sb, "\\\"")) return false; break;
        case '\\': if (!sb_append(sb, "\\\\")) return false; break;
        case '\b': if (!sb_append(sb, "\\b")) return false; break;
        case '\f': if (!sb_append(sb, "\\f")) return false; break;
        case '\n': if (!sb_append(sb, "\\n")) return false; break;
        case '\r': if (!sb_append(sb, "\\r")) return false; break;
        case '\t': if (!sb_append(sb, "\\t")) return false; break;
        default:
            if (c < 0x20) {
                if (!sb_appendf(sb, "\\u%04x", (unsigned)c)) return false;
            } else {
                if (!sb_append_char(sb, (char)c)) return false;
            }
            break;
        }
    }
    return sb_append_char(sb, '"');
}

static bool append_indent(StrBuf *sb, int indent) {
    for (int i = 0; i < indent; i++) {
        if (!sb_append(sb, "  ")) return false;
    }
    return true;
}

static bool stringify_rec(StrBuf *sb, const JsonValue *v, bool pretty, int indent) {
    if (!v) return sb_append(sb, "null");
    switch (v->type) {
    case JSON_NULL:
        return sb_append(sb, "null");
    case JSON_BOOL:
        return sb_append(sb, v->u.boolean ? "true" : "false");
    case JSON_NUMBER: {
        double d = v->u.number;
        if (!isfinite(d)) return sb_append(sb, "null");
        if (d == 0.0) return sb_append_char(sb, '0');
        if (d >= -9007199254740991.0 && d <= 9007199254740991.0 && floor(d) == d) {
            return sb_appendf(sb, "%.0f", d);
        }
        return sb_appendf(sb, "%.17g", d);
    }
    case JSON_STRING:
        return append_escaped_str(sb, v->u.string.ptr, v->u.string.len);
    case JSON_ARRAY: {
        if (v->u.array.count == 0) return sb_append(sb, "[]");
        if (!sb_append_char(sb, '[')) return false;
        if (pretty && !sb_append_char(sb, '\n')) return false;
        for (size_t i = 0; i < v->u.array.count; i++) {
            if (pretty && !append_indent(sb, indent + 1)) return false;
            if (!stringify_rec(sb, v->u.array.items[i], pretty, indent + 1)) return false;
            if (i + 1 < v->u.array.count && !sb_append_char(sb, ',')) return false;
            if (pretty && !sb_append_char(sb, '\n')) return false;
        }
        if (pretty && !append_indent(sb, indent)) return false;
        return sb_append_char(sb, ']');
    }
    case JSON_OBJECT: {
        if (v->u.object.count == 0) return sb_append(sb, "{}");
        if (!sb_append_char(sb, '{')) return false;
        if (pretty && !sb_append_char(sb, '\n')) return false;
        for (size_t i = 0; i < v->u.object.count; i++) {
            if (pretty && !append_indent(sb, indent + 1)) return false;
            const char *k = v->u.object.pairs[i].key;
            if (!append_escaped_str(sb, k, strlen(k))) return false;
            if (!sb_append(sb, pretty ? ": " : ":")) return false;
            if (!stringify_rec(sb, v->u.object.pairs[i].value, pretty, indent + 1)) return false;
            if (i + 1 < v->u.object.count && !sb_append_char(sb, ',')) return false;
            if (pretty && !sb_append_char(sb, '\n')) return false;
        }
        if (pretty && !append_indent(sb, indent)) return false;
        return sb_append_char(sb, '}');
    }
    }
    return false;
}

char *json_stringify(const JsonValue *v, bool pretty) {
    StrBuf sb;
    sb_init(&sb);
    if (!stringify_rec(&sb, v, pretty, 0)) {
        sb_free(&sb);
        return NULL;
    }
    return sb_take(&sb);
}

bool json_write_file(const char *path, const JsonValue *v, bool pretty, int mode) {
    char *s = json_stringify(v, pretty);
    if (!s) return false;
    size_t len = strlen(s);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)mode);
    if (fd < 0) {
        free(s);
        return false;
    }
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, s + written, len - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            free(s);
            return false;
        }
        written += (size_t)n;
    }
    if (pretty) {
        ssize_t n = write(fd, "\n", 1);
        (void)n;
    }
    close(fd);
    free(s);
    return true;
}
