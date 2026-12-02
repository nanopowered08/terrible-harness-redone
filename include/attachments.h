#ifndef ASKGPT_ATTACHMENTS_H
#define ASKGPT_ATTACHMENTS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *name;
    char *media_type;
    char *base64_data;
    size_t byte_len;
} ImageAttachment;

typedef struct {
    char *text;
    ImageAttachment *images;
    size_t image_count;
} ParsedAttachments;

const char *sniff_image_mime(const unsigned char *buf, size_t len);
char *base64_encode(const unsigned char *buf, size_t len);
bool extract_piped_image(const unsigned char *buf, size_t len, ImageAttachment *out);
bool parse_attachments(const char *input, ParsedAttachments *out, char *errbuf, size_t errbuf_sz);
void parsed_attachments_free(ParsedAttachments *out);
void image_attachment_free(ImageAttachment *img);

#endif /* ASKGPT_ATTACHMENTS_H */
