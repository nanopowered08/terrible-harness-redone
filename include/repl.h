#ifndef ASKGPT_REPL_H
#define ASKGPT_REPL_H

#include "attachments.h"
#include "config.h"

#include <stdbool.h>

int run_repl(AskGptConfig *cfg);
int run_one_shot(AskGptConfig *cfg,
                 const char *prompt,
                 const ImageAttachment *piped_img,
                 bool stateless,
                 bool show_think);

#endif /* ASKGPT_REPL_H */
