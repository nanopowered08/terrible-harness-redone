#include "repl.h"
#include "openai.h"
#include "reasoning.h"
#include "strbuf.h"
#include "tools.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_help(void) {
    printf("\n\033[1mAvailable Commands:\033[0m\n");
    printf("  \033[36m/clear\033[0m                 Clear conversation history in .context.json\n");
    printf("  \033[36m/system\033[0m                Reload and display .system.txt\n");
    printf("  \033[36m/system global|local\033[0m   Prefer ~/.terrible-harness/.system.txt or ./.system.txt\n");
    printf("  \033[36m/think\033[0m                 Toggle thinking visibility (or press Ctrl+T during stream)\n");
    printf("  \033[36m/reasoning\033[0m             View last reasoning trace from .reasoning.json\n");
    printf("  \033[36m/tools\033[0m                 List available built-in tools\n");
    printf("  \033[36m/model\033[0m                 Show current provider, model, and endpoint\n");
    printf("  \033[36m/file=<path>\033[0m           Inline a text file into the message turn\n");
    printf("  \033[36m/image=<path>\033[0m          Attach an image into the message turn\n");
    printf("  \033[36m/help\033[0m                  Show this help message\n");
    printf("  \033[36m/exit\033[0m                  Exit askgpt\n\n");
}

static char *trim_copy(const char *s) {
    if (!s) return xstrdup("");
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    return xstrndup(s, len);
}

int run_repl(AskGptConfig *cfg) {
    ChatContext ctx;
    context_init(&ctx);
    context_load(&ctx, CONTEXT_FILE);

    bool prefer_global = false;
    char *prompt_source = NULL;
    char *user_sys = load_user_system_prompt(prefer_global, &prompt_source);
    char *full_sys = compose_full_system_prompt(user_sys);
    bool thinking_visible = cfg->thinking_visible;

    printf("\n\033[1;35m┌────────────────────────────────────────────────┐\033[0m\n");
    printf("\033[1;35m│              askgpt (native C)                 │\033[0m\n");
    printf("\033[1;35m└────────────────────────────────────────────────┘\033[0m\n");
    printf("\033[2mProvider:\033[0m       \033[36m%s\033[0m\n", cfg->provider ? cfg->provider : "openai");
    printf("\033[2mModel:\033[0m          \033[32m%s\033[0m\n", cfg->model ? cfg->model : "");
    printf("\033[2mEndpoint:\033[0m       %s\n", cfg->base_url ? cfg->base_url : "");
    if (ctx.count > 0) {
        printf("\033[2mContext:\033[0m        \033[33m%zu messages loaded from %s\033[0m\n", ctx.count, CONTEXT_FILE);
    } else {
        printf("\033[2mContext:\033[0m        \033[2mempty (%s)\033[0m\n", CONTEXT_FILE);
    }
    if (user_sys && prompt_source) {
        printf("\033[2mSystem Prompt:\033[0m  \033[32mloaded from %s\033[0m\n", prompt_source);
    } else {
        printf("\033[2mSystem Prompt:\033[0m  \033[2mnone (%s)\033[0m\n", SYSTEM_FILE);
    }
    printf("\033[2mThinking:\033[0m       %s \033[2m[Ctrl+T to toggle]\033[0m\n",
           thinking_visible ? "\033[32mVisible\033[0m" : "\033[33mHidden (saving to .reasoning.json)\033[0m");
    printf("\033[2mTools:\033[0m          \033[36mexecute_command, read_file, write_file, list_files\033[0m\n");
    printf("\033[2mType /help for slash commands, or type your message to chat.\033[0m\n\n");

    char line_buf[16384];
    for (;;) {
        printf("\033[1;34maskgpt> \033[0m");
        fflush(stdout);
        if (!fgets(line_buf, sizeof(line_buf), stdin)) {
            printf("\n\033[33mSession closed.\033[0m\n");
            break;
        }

        char *trimmed = trim_copy(line_buf);
        if (!trimmed || trimmed[0] == '\0') {
            free(trimmed);
            continue;
        }

        if (strcmp(trimmed, "/exit") == 0 || strcmp(trimmed, "/quit") == 0) {
            free(trimmed);
            printf("\033[33mGoodbye!\033[0m\n");
            break;
        }
        if (strcmp(trimmed, "/help") == 0) {
            free(trimmed);
            print_help();
            continue;
        }
        if (strcmp(trimmed, "/clear") == 0) {
            free(trimmed);
            context_clear(CONTEXT_FILE);
            context_free(&ctx);
            printf("\033[32mContext cleared. Started fresh conversation.\033[0m\n");
            continue;
        }
        if (strcmp(trimmed, "/think") == 0) {
            free(trimmed);
            thinking_visible = !thinking_visible;
            printf("\033[35mThinking visibility is now: %s\033[0m\n", thinking_visible ? "ON" : "OFF");
            continue;
        }
        if (strcmp(trimmed, "/reasoning") == 0) {
            free(trimmed);
            JsonValue *r = load_reasoning_file(REASONING_FILE);
            const char *txt = r ? json_object_get_string(r, "reasoning") : NULL;
            if (txt && *txt) {
                const char *m = json_object_get_string(r, "model");
                const char *ts = json_object_get_string(r, "timestamp");
                printf("\n\033[35mLast Reasoning [%s @ %s]:\033[0m\n\033[2;3m%s\033[0m\n\n",
                       m ? m : "unknown", ts ? ts : "", txt);
            } else {
                printf("\033[33mNo saved reasoning found in %s yet.\033[0m\n", REASONING_FILE);
            }
            json_free(r);
            continue;
        }
        if (strcmp(trimmed, "/tools") == 0) {
            free(trimmed);
            tools_print_list();
            printf("\n");
            continue;
        }
        if (strcmp(trimmed, "/model") == 0) {
            free(trimmed);
            printf("\033[36mCurrent Provider:\033[0m %s\n", cfg->provider ? cfg->provider : "");
            printf("\033[32mCurrent Model:\033[0m    %s\n", cfg->model ? cfg->model : "");
            printf("\033[2mCurrent Endpoint:\033[0m %s\n", cfg->base_url ? cfg->base_url : "");
            continue;
        }
        if (strcmp(trimmed, "/system global") == 0 || strcmp(trimmed, "/system local") == 0) {
            prefer_global = (strcmp(trimmed, "/system global") == 0);
            free(trimmed);
            free(user_sys);
            free(prompt_source);
            free(full_sys);
            user_sys = load_user_system_prompt(prefer_global, &prompt_source);
            full_sys = compose_full_system_prompt(user_sys);
            printf("\033[32mSystem prompt source: %s\033[0m\n",
                   prefer_global ? "global (~/.terrible-harness/.system.txt)" : "local (.system.txt, global fallback)");
            continue;
        }
        if (strcmp(trimmed, "/system") == 0) {
            free(trimmed);
            free(user_sys);
            free(prompt_source);
            free(full_sys);
            user_sys = load_user_system_prompt(prefer_global, &prompt_source);
            full_sys = compose_full_system_prompt(user_sys);
            if (user_sys) {
                printf("\n\033[36mCurrent System Prompt (%s):\033[0m\n%s\n\033[2m(Harness rules are added on top.)\033[0m\n\n",
                       prompt_source ? prompt_source : SYSTEM_FILE, user_sys);
            } else {
                printf("\033[33mNo %s found.\033[0m\n", SYSTEM_FILE);
            }
            continue;
        }

        ParsedAttachments att;
        char err[512];
        if (!parse_attachments(trimmed, &att, err, sizeof(err))) {
            printf("\033[31m%s\033[0m\n\n", err);
            free(trimmed);
            continue;
        }
        free(trimmed);

        const char *turn_text = (att.text && att.text[0]) ? att.text : (att.image_count > 0 ? "Describe this image." : "");
        if (!turn_text[0] && att.image_count == 0) {
            parsed_attachments_free(&att);
            continue;
        }

        /* Build stored text for .context.json */
        StrBuf stored;
        sb_init(&stored);
        sb_append(&stored, turn_text);
        for (size_t i = 0; i < att.image_count; i++) {
            sb_appendf(&stored, "\n[image attached: %s, %s, %zu bytes]",
                       att.images[i].name, att.images[i].media_type, att.images[i].byte_len);
        }
        char *stored_text = sb_take(&stored);

        ReasoningManager rm;
        reasoning_init(&rm, thinking_visible, cfg->model);

        char *assistant_text = NULL;
        bool aborted = false;
        bool ok = openai_run_turn(cfg,
                                  &ctx,
                                  turn_text,
                                  att.images,
                                  att.image_count,
                                  full_sys,
                                  true,
                                  &rm,
                                  &assistant_text,
                                  &aborted,
                                  err,
                                  sizeof(err));

        thinking_visible = rm.visible;
        reasoning_free(&rm);
        parsed_attachments_free(&att);

        if (aborted) {
            printf("\033[33m[Generation cancelled]\033[0m\n\n");
            free(stored_text);
            free(assistant_text);
            continue;
        }

        if (!ok) {
            fprintf(stderr, "\n\033[31mError: %s\033[0m\n\n", err[0] ? err : "Request failed");
            free(stored_text);
            free(assistant_text);
            continue;
        }

        printf("\n\n");
        if (stored_text) {
            context_push(&ctx, "user", stored_text);
        }
        if (assistant_text && assistant_text[0]) {
            context_push(&ctx, "assistant", assistant_text);
        }
        context_save(&ctx, CONTEXT_FILE);

        free(stored_text);
        free(assistant_text);
    }

    free(user_sys);
    free(prompt_source);
    free(full_sys);
    context_free(&ctx);
    return 0;
}

int run_one_shot(AskGptConfig *cfg,
                 const char *prompt,
                 const ImageAttachment *piped_img,
                 bool stateless,
                 bool show_think) {
    ChatContext ctx;
    context_init(&ctx);
    if (!stateless) {
        context_load(&ctx, CONTEXT_FILE);
    }

    char *prompt_source = NULL;
    char *user_sys = load_user_system_prompt(false, &prompt_source);
    char *full_sys = compose_full_system_prompt(user_sys);

    ParsedAttachments att;
    memset(&att, 0, sizeof(att));
    char err[512];
    if (!parse_attachments(prompt, &att, err, sizeof(err))) {
        fprintf(stderr, "\033[31mError: %s\033[0m\n", err);
        free(user_sys);
        free(prompt_source);
        free(full_sys);
        context_free(&ctx);
        return 1;
    }

    /* Combine piped image if present */
    size_t total_imgs = att.image_count + (piped_img ? 1 : 0);
    ImageAttachment *all_imgs = NULL;
    if (total_imgs > 0) {
        all_imgs = calloc(total_imgs, sizeof(ImageAttachment));
        for (size_t i = 0; i < att.image_count; i++) {
            all_imgs[i] = att.images[i];
        }
        if (piped_img) {
            all_imgs[att.image_count] = *piped_img;
        }
    }

    const char *turn_text = (att.text && att.text[0]) ? att.text : (total_imgs > 0 ? "Describe this image." : "");

    ReasoningManager rm;
    reasoning_init(&rm, show_think || cfg->thinking_visible, cfg->model);

    char *assistant_text = NULL;
    bool aborted = false;
    bool ok = openai_run_turn(cfg,
                              &ctx,
                              turn_text,
                              all_imgs,
                              total_imgs,
                              full_sys,
                              true,
                              &rm,
                              &assistant_text,
                              &aborted,
                              err,
                              sizeof(err));

    free(all_imgs);
    reasoning_free(&rm);

    int rc = 0;
    if (aborted) {
        printf("\033[33m[Generation cancelled]\033[0m\n");
    } else if (!ok) {
        fprintf(stderr, "\n\033[31mError: %s\033[0m\n", err[0] ? err : "Request failed");
        rc = 1;
    } else {
        printf("\n");
        if (!stateless) {
            context_push(&ctx, "user", turn_text);
            if (assistant_text && assistant_text[0]) {
                context_push(&ctx, "assistant", assistant_text);
            }
            context_save(&ctx, CONTEXT_FILE);
        }
    }

    free(assistant_text);
    parsed_attachments_free(&att);
    free(user_sys);
    free(prompt_source);
    free(full_sys);
    context_free(&ctx);
    return rc;
}
