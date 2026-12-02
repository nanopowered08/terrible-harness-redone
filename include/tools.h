#ifndef ASKGPT_TOOLS_H
#define ASKGPT_TOOLS_H

#include "json.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char **paths;
    size_t count;
    size_t cap;
} ReadTracker;

void read_tracker_init(ReadTracker *rt);
void read_tracker_free(ReadTracker *rt);
void read_tracker_mark(ReadTracker *rt, const char *path);
bool read_tracker_has(const ReadTracker *rt, const char *path);

JsonValue *tools_build_openai_schema(void);
void tools_print_list(void);

char *tools_execute(const char *name,
                    const char *args_json,
                    bool auto_approve,
                    ReadTracker *rt);

#endif /* ASKGPT_TOOLS_H */
