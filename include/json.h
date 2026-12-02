#ifndef ASKGPT_JSON_H
#define ASKGPT_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JsonType;

typedef struct JsonValue JsonValue;

typedef struct {
    char *key;
    JsonValue *value;
} JsonPair;

struct JsonValue {
    JsonType type;
    union {
        bool boolean;
        double number;
        struct {
            char *ptr;
            size_t len;
        } string;
        struct {
            JsonValue **items;
            size_t count;
            size_t cap;
        } array;
        struct {
            JsonPair *pairs;
            size_t count;
            size_t cap;
        } object;
    } u;
};

JsonValue *json_new_null(void);
JsonValue *json_new_bool(bool b);
JsonValue *json_new_number(double n);
JsonValue *json_new_string(const char *s);
JsonValue *json_new_string_n(const char *s, size_t len);
JsonValue *json_new_array(void);
JsonValue *json_new_object(void);
JsonValue *json_clone(const JsonValue *v);
void json_free(JsonValue *v);

bool json_array_push(JsonValue *arr, JsonValue *item);
bool json_object_set(JsonValue *obj, const char *key, JsonValue *val);
JsonValue *json_object_get(const JsonValue *obj, const char *key);
const char *json_object_get_string(const JsonValue *obj, const char *key);
bool json_object_get_bool(const JsonValue *obj, const char *key, bool fallback);
double json_object_get_number(const JsonValue *obj, const char *key, double fallback);
bool json_object_remove(JsonValue *obj, const char *key);

JsonValue *json_parse(const char *text, char *errbuf, size_t errbuf_sz);
JsonValue *json_parse_file(const char *path, char *errbuf, size_t errbuf_sz);

char *json_stringify(const JsonValue *v, bool pretty);
bool json_write_file(const char *path, const JsonValue *v, bool pretty, int mode);

#endif /* ASKGPT_JSON_H */
