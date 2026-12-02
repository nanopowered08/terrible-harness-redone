#include "attachments.h"
#include "config.h"
#include "repl.h"
#include "strbuf.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void print_usage(const char *prog) {
    printf("Usage: %s [options] [prompt...]\n\n", prog);
    printf("AskGPT (native C rewrite) - OpenAI-compatible AI CLI & REPL\n\n");
    printf("Options:\n");
    printf("  -p, --provider <name>   Provider (openai, groq, ollama, openrouter, custom)\n");
    printf("  -m, --model <model>     Model identifier\n");
    printf("  -b, --base-url <url>    Override OpenAI-compatible base URL\n");
    printf("  -c, --config <path>     Path to config.json\n");
    printf("      --stateless         Do not read or write .context.json\n");
    printf("      --think             Show reasoning/thinking output\n");
    printf("      --yolo              Auto-approve all tool executions\n");
    printf("      --clear             Clear .context.json and exit\n");
    printf("  -v, --version           Print version\n");
    printf("  -h, --help              Show this help\n");
}

static bool read_all_stdin(unsigned char **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0;
    if (isatty(STDIN_FILENO)) return true;

    StrBuf sb;
    sb_init(&sb);
    unsigned char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), stdin)) > 0) {
        if (!sb_append_n(&sb, (const char *)buf, n)) {
            sb_free(&sb);
            return false;
        }
    }
    *out_len = sb.len;
    *out_buf = (unsigned char *)sb_take(&sb);
    return true;
}

int main(int argc, char **argv) {
    const char *opt_provider = NULL;
    const char *opt_model = NULL;
    const char *opt_base_url = NULL;
    const char *opt_config = NULL;
    bool opt_stateless = false;
    bool opt_think = false;
    bool opt_yolo = false;
    bool opt_clear = false;

    StrBuf prompt_args;
    sb_init(&prompt_args);

    bool stop_flags = false;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!stop_flags && strcmp(a, "--") == 0) {
            stop_flags = true;
            continue;
        }
        if (!stop_flags && (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0)) {
            print_usage(argv[0]);
            sb_free(&prompt_args);
            return 0;
        }
        if (!stop_flags && (strcmp(a, "-v") == 0 || strcmp(a, "--version") == 0)) {
            printf("askgpt %s\n", ASKGPT_VERSION);
            sb_free(&prompt_args);
            return 0;
        }
        if (!stop_flags && strcmp(a, "--stateless") == 0) {
            opt_stateless = true;
            continue;
        }
        if (!stop_flags && strcmp(a, "--think") == 0) {
            opt_think = true;
            continue;
        }
        if (!stop_flags && strcmp(a, "--yolo") == 0) {
            opt_yolo = true;
            continue;
        }
        if (!stop_flags && strcmp(a, "--clear") == 0) {
            opt_clear = true;
            continue;
        }
        if (!stop_flags && (strcmp(a, "-p") == 0 || strcmp(a, "--provider") == 0)) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Missing value for %s\n", a);
                sb_free(&prompt_args);
                return 1;
            }
            opt_provider = argv[++i];
            continue;
        }
        if (!stop_flags && (strcmp(a, "-m") == 0 || strcmp(a, "--model") == 0)) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Missing value for %s\n", a);
                sb_free(&prompt_args);
                return 1;
            }
            opt_model = argv[++i];
            continue;
        }
        if (!stop_flags && (strcmp(a, "-b") == 0 || strcmp(a, "--base-url") == 0)) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Missing value for %s\n", a);
                sb_free(&prompt_args);
                return 1;
            }
            opt_base_url = argv[++i];
            continue;
        }
        if (!stop_flags && (strcmp(a, "-c") == 0 || strcmp(a, "--config") == 0)) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Missing value for %s\n", a);
                sb_free(&prompt_args);
                return 1;
            }
            opt_config = argv[++i];
            continue;
        }

        if (prompt_args.len > 0) sb_append_char(&prompt_args, ' ');
        sb_append(&prompt_args, a);
    }

    if (opt_clear) {
        bool ok = context_clear(CONTEXT_FILE);
        sb_free(&prompt_args);
        if (ok) {
            printf("\033[32mCleared %s.\033[0m\n", CONTEXT_FILE);
            return 0;
        }
        fprintf(stderr, "\033[31mFailed to clear %s.\033[0m\n", CONTEXT_FILE);
        return 1;
    }

    load_dotenv_files();
    curl_global_init(CURL_GLOBAL_DEFAULT);

    AskGptConfig *cfg = config_load(opt_config);
    if (!cfg) {
        if (opt_base_url || opt_provider) {
            cfg = calloc(1, sizeof(AskGptConfig));
            cfg->provider = xstrdup(opt_provider ? opt_provider : "custom");
            cfg->base_url = xstrdup(opt_base_url ? opt_base_url : default_base_url_for_provider(cfg->provider));
            cfg->model = xstrdup(opt_model ? opt_model : default_model_for_provider(cfg->provider));
            cfg->max_steps = DEFAULT_MAX_STEPS;
        } else if (isatty(STDIN_FILENO)) {
            cfg = config_run_wizard();
        }
    }

    if (!cfg) {
        fprintf(stderr, "\033[31mNo configuration found. Set OPENAI_API_KEY / GROQ_API_KEY or run interactively to create config.json.\033[0m\n");
        sb_free(&prompt_args);
        curl_global_cleanup();
        return 1;
    }

    if (opt_provider) {
        free(cfg->provider);
        cfg->provider = xstrdup(opt_provider);
        if (!opt_base_url) {
            free(cfg->base_url);
            cfg->base_url = xstrdup(default_base_url_for_provider(opt_provider));
        }
    }
    if (opt_model) {
        free(cfg->model);
        cfg->model = xstrdup(opt_model);
    }
    if (opt_base_url) {
        free(cfg->base_url);
        cfg->base_url = xstrdup(opt_base_url);
        size_t blen = strlen(cfg->base_url);
        while (blen > 0 && cfg->base_url[blen - 1] == '/') {
            cfg->base_url[--blen] = '\0';
        }
    }
    if (opt_yolo) cfg->auto_approve = true;
    if (opt_think) cfg->thinking_visible = true;

    unsigned char *stdin_buf = NULL;
    size_t stdin_len = 0;
    read_all_stdin(&stdin_buf, &stdin_len);

    ImageAttachment piped_img;
    bool has_piped_img = extract_piped_image(stdin_buf, stdin_len, &piped_img);

    StrBuf final_prompt;
    sb_init(&final_prompt);
    if (!has_piped_img && stdin_buf && stdin_len > 0) {
        /* Trim piped text */
        const char *s = (const char *)stdin_buf;
        size_t l = stdin_len;
        while (l > 0 && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) { s++; l--; }
        while (l > 0 && (s[l - 1] == ' ' || s[l - 1] == '\t' || s[l - 1] == '\n' || s[l - 1] == '\r')) l--;
        if (l > 0 && prompt_args.len > 0) {
            sb_append_n(&final_prompt, prompt_args.data, prompt_args.len);
            sb_append(&final_prompt, "\n\n[Piped Input]:\n");
            sb_append_n(&final_prompt, s, l);
        } else if (l > 0) {
            sb_append_n(&final_prompt, s, l);
        } else if (prompt_args.len > 0) {
            sb_append_n(&final_prompt, prompt_args.data, prompt_args.len);
        }
    } else if (prompt_args.len > 0) {
        sb_append_n(&final_prompt, prompt_args.data, prompt_args.len);
    } else if (has_piped_img) {
        sb_append(&final_prompt, "Describe this image.");
    }

    int rc = 0;
    if (final_prompt.len > 0) {
        rc = run_one_shot(cfg,
                          final_prompt.data,
                          has_piped_img ? &piped_img : NULL,
                          opt_stateless,
                          opt_think);
    } else {
        rc = run_repl(cfg);
    }

    if (has_piped_img) image_attachment_free(&piped_img);
    free(stdin_buf);
    sb_free(&final_prompt);
    sb_free(&prompt_args);
    config_free(cfg);
    curl_global_cleanup();
    return rc;
}
