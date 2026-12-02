#include "attachments.h"
#include "strbuf.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_IMAGE_BYTES (10u * 1024u * 1024u)
#define MAX_FILE_BYTES  (200u * 1024u)

static const char B64_TABLE[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

const char *sniff_image_mime(const unsigned char *buf, size_t len) {
    if (!buf) return NULL;
    if (len >= 3 && buf[0] == 0xFF && buf[1] == 0xD8 && buf[2] == 0xFF) {
        return "image/jpeg";
    }
    if (len >= 4 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
        return "image/png";
    }
    if (len >= 3 && buf[0] == 'G' && buf[1] == 'I' && buf[2] == 'F') {
        return "image/gif";
    }
    if (len >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WEBP", 4) == 0) {
        return "image/webp";
    }
    return NULL;
}

char *base64_encode(const unsigned char *buf, size_t len) {
    size_t out_len = ((len + 2) / 3) * 4;
    char *out = malloc(out_len + 1);
    if (!out) return NULL;

    size_t j = 0;
    for (size_t i = 0; i < len; i += 3) {
        unsigned a = buf[i];
        unsigned b = (i + 1 < len) ? buf[i + 1] : 0;
        unsigned c = (i + 2 < len) ? buf[i + 2] : 0;
        unsigned triple = (a << 16) | (b << 8) | c;

        out[j++] = B64_TABLE[(triple >> 18) & 0x3F];
        out[j++] = B64_TABLE[(triple >> 12) & 0x3F];
        out[j++] = (i + 1 < len) ? B64_TABLE[(triple >> 6) & 0x3F] : '=';
        out[j++] = (i + 2 < len) ? B64_TABLE[triple & 0x3F] : '=';
    }
    out[j] = '\0';
    return out;
}

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static bool base64_decode_if_valid(const unsigned char *in, size_t len, unsigned char **out_buf, size_t *out_len) {
    if (len == 0) return false;
    size_t check = len < 200 ? len : 200;
    for (size_t i = 0; i < check; i++) {
        unsigned char c = in[i];
        if (!isalnum(c) && c != '+' && c != '/' && c != '=' && !isspace(c)) {
            return false;
        }
    }

    unsigned char *dst = malloc((len / 4 + 1) * 3 + 1);
    if (!dst) return false;

    size_t d = 0;
    int vals[4];
    int n = 0;
    int pad = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = in[i];
        if (isspace(c)) continue;
        if (c == '=') {
            vals[n++] = 0;
            pad++;
        } else {
            int v = b64_val(c);
            if (v < 0) {
                free(dst);
                return false;
            }
            if (pad > 0) {
                free(dst);
                return false;
            }
            vals[n++] = v;
        }
        if (n == 4) {
            dst[d++] = (unsigned char)((vals[0] << 2) | (vals[1] >> 4));
            if (pad < 2) dst[d++] = (unsigned char)(((vals[1] & 0xF) << 4) | (vals[2] >> 2));
            if (pad < 1) dst[d++] = (unsigned char)(((vals[2] & 0x3) << 6) | vals[3]);
            n = 0;
            pad = 0;
        }
    }
    if (n != 0) {
        free(dst);
        return false;
    }
    *out_buf = dst;
    *out_len = d;
    return true;
}

bool extract_piped_image(const unsigned char *buf, size_t len, ImageAttachment *out) {
    memset(out, 0, sizeof(*out));
    if (!buf || len == 0) return false;

    const char *mime = sniff_image_mime(buf, len);
    if (mime) {
        char *b64 = base64_encode(buf, len);
        if (!b64) return false;
        out->name = xstrdup("stdin");
        out->media_type = xstrdup(mime);
        out->base64_data = b64;
        out->byte_len = len;
        return true;
    }

    unsigned char *decoded = NULL;
    size_t dec_len = 0;
    if (base64_decode_if_valid(buf, len, &decoded, &dec_len)) {
        mime = sniff_image_mime(decoded, dec_len);
        if (mime) {
            char *b64 = base64_encode(decoded, dec_len);
            free(decoded);
            if (!b64) return false;
            out->name = xstrdup("stdin");
            out->media_type = xstrdup(mime);
            out->base64_data = b64;
            out->byte_len = dec_len;
            return true;
        }
        free(decoded);
    }
    return false;
}

static char *expand_tilde(const char *raw) {
    if (strcmp(raw, "~") == 0) {
        const char *home = getenv("HOME");
        return xstrdup(home ? home : ".");
    }
    if (strncmp(raw, "~/", 2) == 0) {
        const char *home = getenv("HOME");
        if (home) {
            StrBuf sb;
            sb_init(&sb);
            sb_appendf(&sb, "%s/%s", home, raw + 2);
            return sb_take(&sb);
        }
    }
    return xstrdup(raw);
}

static const char *base_name_of(const char *p) {
    const char *slash = strrchr(p, '/');
    return slash ? slash + 1 : p;
}

static bool read_file_bytes(const char *path, size_t max_bytes, unsigned char **out_buf, size_t *out_len, char *errbuf, size_t errbuf_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(errbuf, errbuf_sz, "File not found: %s (%s)", path, strerror(errno));
        return false;
    }
    unsigned char *buf = malloc(max_bytes + 1);
    if (!buf) {
        fclose(f);
        snprintf(errbuf, errbuf_sz, "Out of memory");
        return false;
    }
    size_t total = 0;
    while (total <= max_bytes) {
        size_t n = fread(buf + total, 1, max_bytes + 1 - total, f);
        if (n == 0) break;
        total += n;
    }
    fclose(f);
    if (total > max_bytes) {
        free(buf);
        snprintf(errbuf, errbuf_sz, "%s exceeds size limit (%zu bytes)", base_name_of(path), max_bytes);
        return false;
    }
    buf[total] = '\0';
    *out_buf = buf;
    *out_len = total;
    return true;
}

void image_attachment_free(ImageAttachment *img) {
    if (!img) return;
    free(img->name);
    free(img->media_type);
    free(img->base64_data);
    memset(img, 0, sizeof(*img));
}

void parsed_attachments_free(ParsedAttachments *out) {
    if (!out) return;
    free(out->text);
    for (size_t i = 0; i < out->image_count; i++) {
        image_attachment_free(&out->images[i]);
    }
    free(out->images);
    memset(out, 0, sizeof(*out));
}

bool parse_attachments(const char *input, ParsedAttachments *out, char *errbuf, size_t errbuf_sz) {
    memset(out, 0, sizeof(*out));
    if (errbuf && errbuf_sz > 0) errbuf[0] = '\0';
    if (!input) {
        out->text = xstrdup("");
        return out->text != NULL;
    }

    StrBuf prompt_sb;
    StrBuf files_sb;
    sb_init(&prompt_sb);
    sb_init(&files_sb);

    const char *p = input;
    while (*p != '\0') {
        bool is_image = false;
        size_t tag_len = 0;
        if ((p == input || isspace((unsigned char)p[-1])) && strncmp(p, "/image=", 7) == 0) {
            is_image = true;
            tag_len = 7;
        } else if ((p == input || isspace((unsigned char)p[-1])) && strncmp(p, "/file=", 6) == 0) {
            is_image = false;
            tag_len = 6;
        }

        if (tag_len > 0) {
            const char *val_start = p + tag_len;
            const char *val_end = val_start;
            char quote = '\0';
            if (*val_start == '"' || *val_start == '\'') {
                quote = *val_start++;
                val_end = val_start;
                while (*val_end && *val_end != quote) val_end++;
                p = (*val_end == quote) ? val_end + 1 : val_end;
            } else {
                while (*val_end && !isspace((unsigned char)*val_end)) val_end++;
                p = val_end;
            }

            char *raw_path = xstrndup(val_start, (size_t)(val_end - val_start));
            char *expanded = expand_tilde(raw_path ? raw_path : "");
            free(raw_path);
            if (!expanded) {
                sb_free(&prompt_sb);
                sb_free(&files_sb);
                parsed_attachments_free(out);
                snprintf(errbuf, errbuf_sz, "Out of memory");
                return false;
            }

            unsigned char *bytes = NULL;
            size_t len = 0;
            size_t cap = is_image ? MAX_IMAGE_BYTES : MAX_FILE_BYTES;
            if (!read_file_bytes(expanded, cap, &bytes, &len, errbuf, errbuf_sz)) {
                free(expanded);
                sb_free(&prompt_sb);
                sb_free(&files_sb);
                parsed_attachments_free(out);
                return false;
            }

            const char *bname = base_name_of(expanded);
            if (is_image) {
                const char *mime = sniff_image_mime(bytes, len);
                if (!mime) {
                    snprintf(errbuf, errbuf_sz, "%s is not a supported jpg/png/gif/webp image", bname);
                    free(bytes);
                    free(expanded);
                    sb_free(&prompt_sb);
                    sb_free(&files_sb);
                    parsed_attachments_free(out);
                    return false;
                }
                char *b64 = base64_encode(bytes, len);
                free(bytes);
                if (!b64) {
                    free(expanded);
                    sb_free(&prompt_sb);
                    sb_free(&files_sb);
                    parsed_attachments_free(out);
                    snprintf(errbuf, errbuf_sz, "Out of memory");
                    return false;
                }
                ImageAttachment *arr = realloc(out->images, (out->image_count + 1) * sizeof(ImageAttachment));
                if (!arr) {
                    free(b64);
                    free(expanded);
                    sb_free(&prompt_sb);
                    sb_free(&files_sb);
                    parsed_attachments_free(out);
                    snprintf(errbuf, errbuf_sz, "Out of memory");
                    return false;
                }
                out->images = arr;
                out->images[out->image_count++] = (ImageAttachment){
                    .name = xstrdup(bname),
                    .media_type = xstrdup(mime),
                    .base64_data = b64,
                    .byte_len = len
                };
            } else {
                sb_appendf(&files_sb, "\n\n[File: %s]\n%s\n[End of %s]", bname, (const char *)bytes, bname);
                free(bytes);
            }
            free(expanded);
            continue;
        }

        sb_append_char(&prompt_sb, *p++);
    }

    char *prompt_raw = sb_take(&prompt_sb);
    char *files_raw = sb_take(&files_sb);

    /* Trim leading/trailing whitespace on prompt_raw */
    char *s = prompt_raw ? prompt_raw : "";
    while (*s && isspace((unsigned char)*s)) s++;
    size_t slen = strlen(s);
    while (slen > 0 && isspace((unsigned char)s[slen - 1])) slen--;

    StrBuf combined;
    sb_init(&combined);
    if (slen > 0) sb_append_n(&combined, s, slen);
    if (files_raw && files_raw[0] != '\0') {
        sb_append(&combined, files_raw);
    }

    free(prompt_raw);
    free(files_raw);

    char *final_text = sb_take(&combined);
    char *f = final_text;
    while (f && *f && isspace((unsigned char)*f)) f++;
    out->text = xstrdup(f ? f : "");
    free(final_text);
    return out->text != NULL;
}
