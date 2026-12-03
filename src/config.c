#include "config.h"
#include "strbuf.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool file_exists(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool mkdir_p(const char *dir) {
    if (!dir || !*dir) return false;
    char *tmp = xstrdup(dir);
    if (!tmp) return false;
    size_t len = strlen(tmp);
    if (len > 1 && tmp[len - 1] == '/') tmp[len - 1] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0700) != 0 && errno != EEXIST) {
                free(tmp);
                return false;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0700) != 0 && errno != EEXIST) {
        free(tmp);
        return false;
    }
    free(tmp);
    return true;
}

static bool ensure_parent_dir(const char *filepath) {
    const char *slash = strrchr(filepath, '/');
    if (!slash || slash == filepath) return true;
    char *dir = xstrndup(filepath, (size_t)(slash - filepath));
    if (!dir) return false;
    bool ok = mkdir_p(dir);
    free(dir);
    return ok;
}

static char *read_whole_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    StrBuf sb;
    sb_init(&sb);
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (!sb_append_n(&sb, buf, n)) {
            fclose(f);
            sb_free(&sb);
            return NULL;
        }
    }
    fclose(f);
    return sb_take(&sb);
}

char *get_global_config_dir(void) {
    const char *env_home = getenv("TERRIBLE_HARNESS_HOME");
    if (env_home && env_home[0] != '\0') {
        return xstrdup(env_home);
    }
    const char *home = getenv("HOME");
    if (!home || !*home) home = ".";
    StrBuf sb;
    sb_init(&sb);
    sb_appendf(&sb, "%s/.terrible-harness", home);
    return sb_take(&sb);
}

char *get_global_config_file(void) {
    char *dir = get_global_config_dir();
    if (!dir) return NULL;
    StrBuf sb;
    sb_init(&sb);
    sb_appendf(&sb, "%s/config.json", dir);
    free(dir);
    return sb_take(&sb);
}

char *get_global_system_file(void) {
    char *dir = get_global_config_dir();
    if (!dir) return NULL;
    StrBuf sb;
    sb_init(&sb);
    sb_appendf(&sb, "%s/.system.txt", dir);
    free(dir);
    return sb_take(&sb);
}

static void parse_dotenv_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '\0' || *p == '#') continue;
        if (strncmp(p, "export ", 7) == 0) {
            p += 7;
            while (*p && isspace((unsigned char)*p)) p++;
        }
        char *eq = strchr(p, '=');
        if (!eq) continue;
        char *kend = eq;
        while (kend > p && isspace((unsigned char)kend[-1])) kend--;
        if (kend == p) continue;

        char *key = xstrndup(p, (size_t)(kend - p));
        if (!key) continue;

        char *val = eq + 1;
        while (*val && (*val == ' ' || *val == '\t')) val++;
        size_t vlen = strlen(val);
        while (vlen > 0 && (val[vlen - 1] == '\n' || val[vlen - 1] == '\r' ||
                            val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) {
            vlen--;
        }
        if (vlen >= 2 && ((val[0] == '"' && val[vlen - 1] == '"') ||
                          (val[0] == '\'' && val[vlen - 1] == '\''))) {
            val++;
            vlen -= 2;
        }
        char *vstr = xstrndup(val, vlen);
        if (vstr) {
            /* First .env wins (overwrite = 0) */
            setenv(key, vstr, 0);
            free(vstr);
        }
        free(key);
    }
    fclose(f);
}

void load_dotenv_files(void) {
    parse_dotenv_file(".env");
    char *dir = get_global_config_dir();
    if (dir) {
        StrBuf sb;
        sb_init(&sb);
        sb_appendf(&sb, "%s/.env", dir);
        char *genv = sb_take(&sb);
        if (genv) {
            parse_dotenv_file(genv);
            free(genv);
        }
        free(dir);
    }
}

const char *default_base_url_for_provider(const char *provider) {
    if (!provider) return "https://api.openai.com/v1";
    if (strcmp(provider, "google") == 0) return "https://generativelanguage.googleapis.com/v1beta/openai/";
    if (strcmp(provider, "groq") == 0) return "https://api.groq.com/openai/v1";
    if (strcmp(provider, "ollama") == 0) return "http://localhost:11434/v1";
    if (strcmp(provider, "openrouter") == 0) return "https://openrouter.ai/api/v1";
    return "https://api.openai.com/v1";
}

const char *default_model_for_provider(const char *provider) {
    if (!provider) return "gpt-4o";
    if (strcmp(provider, "gemini") == 0) return "gemini-3.5-flash-lite";
    if (strcmp(provider, "groq") == 0) return "openai/gpt-oss-120b";
    if (strcmp(provider, "ollama") == 0) return "llama3.2";
    if (strcmp(provider, "openrouter") == 0) return "openai/gpt-4o-mini";
    if (strcmp(provider, "custom") == 0) return "custom-model";
    return "gpt-4o";
}

const char *preset_env_var_for_provider(const char *provider) {
    if (!provider) return "OPENAI_API_KEY";
    if (strcmp(provider, "groq") == 0) return "GROQ_API_KEY";
    if (strcmp(provider, "openai") == 0) return "OPENAI_API_KEY";
    if (strcmp(provider, "openrouter") == 0) return "OPENROUTER_API_KEY";
    if (strcmp(provider, "ollama") == 0) return NULL;
    if (strcmp(provider, "custom") == 0) return "ASKGPT_API_KEY";
    return "OPENAI_API_KEY";
}

const char *resolve_env_api_key_for_provider(const char *provider) {
    const char *env_name = preset_env_var_for_provider(provider);
    if (env_name) {
        const char *v = getenv(env_name);
        if (v && v[0] != '\0') return v;
        return NULL;
    }
    if (provider && strcmp(provider, "ollama") == 0) {
        const char *v = getenv("OLLAMA_API_KEY");
        if (v && v[0] != '\0') return v;
    }
    return NULL;
}

bool config_is_known_preset(const char *provider) {
    if (!provider) return false;
    return strcmp(provider, "groq") == 0 ||
           strcmp(provider, "openai") == 0 ||
           strcmp(provider, "openrouter") == 0 ||
           strcmp(provider, "ollama") == 0 ||
           strcmp(provider, "custom") == 0;
}

static char *strip_trailing_slashes(const char *s) {
    if (!s || !*s) return NULL;
    size_t len = strlen(s);
    while (len > 0 && s[len - 1] == '/') len--;
    return xstrndup(s, len);
}

static char *normalize_ollama_base_url(const char *host) {
    char *trimmed = strip_trailing_slashes(host);
    if (!trimmed) return xstrdup(default_base_url_for_provider("ollama"));
    size_t len = strlen(trimmed);
    if (len >= 3 && strcmp(trimmed + len - 3, "/v1") == 0) {
        return trimmed;
    }
    StrBuf sb;
    sb_init(&sb);
    sb_appendf(&sb, "%s/v1", trimmed);
    free(trimmed);
    return sb_take(&sb);
}

static char *find_config_file(const char *custom_path) {
    if (custom_path && custom_path[0] != '\0') {
        return file_exists(custom_path) ? xstrdup(custom_path) : NULL;
    }
    if (file_exists("config.json")) {
        return xstrdup("config.json");
    }
    char *gfile = get_global_config_file();
    if (gfile && file_exists(gfile)) {
        return gfile;
    }
    free(gfile);

    const char *home = getenv("HOME");
    if (home && *home) {
        StrBuf sb;
        sb_init(&sb);
        sb_appendf(&sb, "%s/.askgpt/config.json", home);
        char *legacy = sb_take(&sb);
        if (legacy && file_exists(legacy)) return legacy;
        free(legacy);
    }
    return NULL;
}

AskGptConfig *config_load(const char *custom_path) {
    if (custom_path && custom_path[0] != '\0' && !file_exists(custom_path)) {
        fprintf(stderr, "\033[31mConfig file not found: %s\033[0m\n", custom_path);
        return NULL;
    }
    char *path = find_config_file(custom_path);
    if (!path) {
        const char *groq_key = getenv("GROQ_API_KEY");
        const char *openai_key = getenv("OPENAI_API_KEY");
        const char *openrouter_key = getenv("OPENROUTER_API_KEY");
        const char *askgpt_key = getenv("ASKGPT_API_KEY");
        const char *openai_base = getenv("OPENAI_BASE_URL");
        const char *askgpt_base = getenv("ASKGPT_BASE_URL");
        const char *ollama_host = getenv("OLLAMA_HOST");
        const char *model_env = getenv("MODEL");

        AskGptConfig *cfg = calloc(1, sizeof(AskGptConfig));
        if (!cfg) return NULL;
        cfg->max_steps = DEFAULT_MAX_STEPS;

        if (askgpt_base && *askgpt_base) {
            cfg->provider = xstrdup("custom");
            cfg->base_url = strip_trailing_slashes(askgpt_base);
            cfg->api_key = (askgpt_key && *askgpt_key) ? xstrdup(askgpt_key)
                         : ((openai_key && *openai_key) ? xstrdup(openai_key) : NULL);
            cfg->model = xstrdup(model_env && *model_env ? model_env : default_model_for_provider("custom"));
            return cfg;
        }
        if (groq_key && *groq_key) {
            cfg->provider = xstrdup("groq");
            cfg->api_key = xstrdup(groq_key);
            cfg->base_url = xstrdup(default_base_url_for_provider("groq"));
            cfg->model = xstrdup(model_env && *model_env ? model_env : default_model_for_provider("groq"));
            return cfg;
        }
        if (openrouter_key && *openrouter_key) {
            cfg->provider = xstrdup("openrouter");
            cfg->api_key = xstrdup(openrouter_key);
            cfg->base_url = xstrdup(default_base_url_for_provider("openrouter"));
            cfg->model = xstrdup(model_env && *model_env ? model_env : default_model_for_provider("openrouter"));
            return cfg;
        }
        if ((openai_key && *openai_key) || (openai_base && *openai_base)) {
            cfg->provider = xstrdup("openai");
            cfg->api_key = (openai_key && *openai_key) ? xstrdup(openai_key) : NULL;
            cfg->base_url = strip_trailing_slashes(openai_base && *openai_base ? openai_base : default_base_url_for_provider("openai"));
            cfg->model = xstrdup(model_env && *model_env ? model_env : default_model_for_provider("openai"));
            return cfg;
        }
        if (ollama_host && *ollama_host) {
            const char *okey = resolve_env_api_key_for_provider("ollama");
            cfg->provider = xstrdup("ollama");
            cfg->api_key = okey ? xstrdup(okey) : NULL;
            cfg->base_url = normalize_ollama_base_url(ollama_host);
            cfg->model = xstrdup(model_env && *model_env ? model_env : default_model_for_provider("ollama"));
            return cfg;
        }
        free(cfg);
        return NULL;
    }

    char err[256];
    JsonValue *root = json_parse_file(path, err, sizeof(err));
    if (!root || root->type != JSON_OBJECT) {
        fprintf(stderr, "\033[31mFailed to parse config file %s: %s\033[0m\n",
                path, err[0] ? err : "expected JSON object");
        json_free(root);
        free(path);
        return NULL;
    }

    AskGptConfig *cfg = calloc(1, sizeof(AskGptConfig));
    if (!cfg) {
        json_free(root);
        free(path);
        return NULL;
    }

    const char *prov = json_object_get_string(root, "provider");
    cfg->provider = xstrdup(prov && *prov ? prov : "openai");

    const char *mod = json_object_get_string(root, "model");
    cfg->model = xstrdup(mod && *mod ? mod : default_model_for_provider(cfg->provider));

    const char *key = json_object_get_string(root, "apiKey");
    if (key && *key) cfg->api_key = xstrdup(key);

    const char *burl = json_object_get_string(root, "baseURL");
    if (!burl || !*burl) {
        JsonValue *custom = json_object_get(root, "custom");
        if (custom && custom->type == JSON_OBJECT) {
            burl = json_object_get_string(custom, "url");
        }
    }
    cfg->base_url = strip_trailing_slashes(burl && *burl ? burl : default_base_url_for_provider(cfg->provider));

    JsonValue *thinking = json_object_get(root, "thinking");
    if (thinking && thinking->type == JSON_OBJECT) {
        cfg->thinking_visible = json_object_get_bool(thinking, "defaultVisible", false);
    }
    cfg->auto_approve = json_object_get_bool(root, "autoApproveTools", false);

    double ms = json_object_get_number(root, "maxSteps", DEFAULT_MAX_STEPS);
    cfg->max_steps = (ms >= 1.0 && ms <= 500.0) ? (int)ms : DEFAULT_MAX_STEPS;

    JsonValue *po = json_object_get(root, "providerOptions");
    if (po && po->type == JSON_OBJECT) {
        cfg->provider_options = json_clone(po);
    }

    /* Env overrides matching askgpt behavior */
    const char *env_key = resolve_env_api_key_for_provider(cfg->provider);
    if (env_key) {
        free(cfg->api_key);
        cfg->api_key = xstrdup(env_key);
    }
    if (getenv("OPENAI_BASE_URL") && *getenv("OPENAI_BASE_URL") && strcmp(cfg->provider, "openai") == 0) {
        free(cfg->base_url);
        cfg->base_url = strip_trailing_slashes(getenv("OPENAI_BASE_URL"));
    }
    if (getenv("OLLAMA_HOST") && *getenv("OLLAMA_HOST") && strcmp(cfg->provider, "ollama") == 0) {
        free(cfg->base_url);
        cfg->base_url = normalize_ollama_base_url(getenv("OLLAMA_HOST"));
    }
    if (getenv("MODEL") && *getenv("MODEL")) {
        free(cfg->model);
        cfg->model = xstrdup(getenv("MODEL"));
    }

    cfg->loaded_path = path;
    json_free(root);
    return cfg;
}

bool config_apply_cli_overrides(AskGptConfig *cfg,
                                const char *opt_provider,
                                const char *opt_model,
                                const char *opt_base_url,
                                bool opt_yolo,
                                bool opt_think) {
    if (!cfg) return false;
    if (opt_provider && opt_provider[0] != '\0') {
        bool switched = !cfg->provider || strcmp(cfg->provider, opt_provider) != 0;
        char *new_prov = xstrdup(opt_provider);
        if (!new_prov) return false;
        free(cfg->provider);
        cfg->provider = new_prov;

        if (!opt_base_url && switched) {
            char *new_url = xstrdup(default_base_url_for_provider(opt_provider));
            if (!new_url) return false;
            free(cfg->base_url);
            cfg->base_url = new_url;
        }
        if (switched) {
            const char *env_key = resolve_env_api_key_for_provider(opt_provider);
            free(cfg->api_key);
            cfg->api_key = env_key ? xstrdup(env_key) : NULL;
            if (!opt_model) {
                char *new_model = xstrdup(default_model_for_provider(opt_provider));
                if (!new_model) return false;
                free(cfg->model);
                cfg->model = new_model;
            }
        }
    }
    if (opt_model && opt_model[0] != '\0') {
        char *new_model = xstrdup(opt_model);
        if (!new_model) return false;
        free(cfg->model);
        cfg->model = new_model;
    }
    if (opt_base_url && opt_base_url[0] != '\0') {
        char *new_url = strip_trailing_slashes(opt_base_url);
        if (!new_url) return false;
        free(cfg->base_url);
        cfg->base_url = new_url;
    }
    if (opt_yolo) cfg->auto_approve = true;
    if (opt_think) cfg->thinking_visible = true;
    return true;
}

static void read_prompt_line(const char *prompt, char *buf, size_t sz) {
    printf("%s", prompt);
    fflush(stdout);
    if (!fgets(buf, (int)sz, stdin)) {
        buf[0] = '\0';
        return;
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
        buf[--len] = '\0';
    }
}

AskGptConfig *config_run_wizard(void) {
    printf("\n\033[1;36mFirst time? Let's configure your OpenAI-compatible provider.\033[0m\n");
    printf("  1) Groq       (https://api.groq.com/openai/v1)\n");
    printf("  2) OpenAI     (https://api.openai.com/v1)\n");
    printf("  3) OpenRouter (https://openrouter.ai/api/v1)\n");
    printf("  4) Ollama     (http://localhost:11434/v1)\n");
    printf("  5) Custom     (Any OpenAI-compatible /chat/completions endpoint)\n");

    char choice[64];
    read_prompt_line("Select provider [1-5] (default 1): ", choice, sizeof(choice));

    const char *prov = "groq";
    if (choice[0] == '2') prov = "openai";
    else if (choice[0] == '3') prov = "openrouter";
    else if (choice[0] == '4') prov = "ollama";
    else if (choice[0] == '5') prov = "custom";

    char base_url[512] = "";
    if (strcmp(prov, "custom") == 0 || strcmp(prov, "ollama") == 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Base URL (default %s): ", default_base_url_for_provider(prov));
        read_prompt_line(msg, base_url, sizeof(base_url));
    }
    if (base_url[0] == '\0') {
        snprintf(base_url, sizeof(base_url), "%s", default_base_url_for_provider(prov));
    }

    char api_key[512] = "";
    if (strcmp(prov, "ollama") == 0) {
        read_prompt_line("API key (optional, leave empty for local): ", api_key, sizeof(api_key));
    } else {
        read_prompt_line("API key: ", api_key, sizeof(api_key));
    }

    char model[256] = "";
    char mprompt[256];
    snprintf(mprompt, sizeof(mprompt), "Model name (default %s): ", default_model_for_provider(prov));
    read_prompt_line(mprompt, model, sizeof(model));
    if (model[0] == '\0') {
        snprintf(model, sizeof(model), "%s", default_model_for_provider(prov));
    }

    AskGptConfig *cfg = calloc(1, sizeof(AskGptConfig));
    if (!cfg) return NULL;
    cfg->provider = xstrdup(prov);
    cfg->model = xstrdup(model);
    cfg->api_key = api_key[0] ? xstrdup(api_key) : NULL;
    cfg->base_url = strip_trailing_slashes(base_url);
    cfg->thinking_visible = false;
    cfg->auto_approve = false;
    cfg->max_steps = DEFAULT_MAX_STEPS;

    char *gfile = get_global_config_file();
    if (gfile) {
        if (config_save(cfg, gfile)) {
            printf("\033[32mConfiguration saved to %s\033[0m\n", gfile);
            cfg->loaded_path = gfile;
        } else {
            free(gfile);
        }
    }
    return cfg;
}

bool config_save(const AskGptConfig *cfg, const char *dest_path) {
    if (!cfg || !dest_path) return false;
    if (!ensure_parent_dir(dest_path)) return false;

    JsonValue *root = json_new_object();
    if (!root) return false;
    json_object_set(root, "provider", json_new_string(cfg->provider ? cfg->provider : "openai"));
    json_object_set(root, "model", json_new_string(cfg->model ? cfg->model : "gpt-4o"));
    if (cfg->api_key && cfg->api_key[0]) {
        json_object_set(root, "apiKey", json_new_string(cfg->api_key));
    }
    if (cfg->base_url && cfg->base_url[0]) {
        json_object_set(root, "baseURL", json_new_string(cfg->base_url));
    }
    JsonValue *thinking = json_new_object();
    json_object_set(thinking, "defaultVisible", json_new_bool(cfg->thinking_visible));
    json_object_set(root, "thinking", thinking);
    if (cfg->auto_approve) {
        json_object_set(root, "autoApproveTools", json_new_bool(true));
    }
    if (cfg->max_steps > 0 && cfg->max_steps != DEFAULT_MAX_STEPS) {
        json_object_set(root, "maxSteps", json_new_number(cfg->max_steps));
    }
    if (cfg->provider_options) {
        json_object_set(root, "providerOptions", json_clone(cfg->provider_options));
    }

    bool ok = json_write_file(dest_path, root, true, 0600);
    json_free(root);
    return ok;
}

void config_free(AskGptConfig *cfg) {
    if (!cfg) return;
    free(cfg->provider);
    free(cfg->model);
    free(cfg->api_key);
    free(cfg->base_url);
    json_free(cfg->provider_options);
    free(cfg->loaded_path);
    free(cfg);
}

/* --- Context --- */

void context_init(ChatContext *ctx) {
    ctx->items = NULL;
    ctx->count = 0;
    ctx->cap = 0;
}

void context_free(ChatContext *ctx) {
    if (!ctx) return;
    for (size_t i = 0; i < ctx->count; i++) {
        free(ctx->items[i].role);
        free(ctx->items[i].content);
    }
    free(ctx->items);
    context_init(ctx);
}

bool context_push(ChatContext *ctx, const char *role, const char *content) {
    if (!ctx || !role || !content) return false;
    if (ctx->count == ctx->cap) {
        size_t next = ctx->cap ? ctx->cap * 2 : 16;
        ChatMessage *p = realloc(ctx->items, next * sizeof(ChatMessage));
        if (!p) return false;
        ctx->items = p;
        ctx->cap = next;
    }
    char *r = xstrdup(role);
    char *c = xstrdup(content);
    if (!r || !c) {
        free(r);
        free(c);
        return false;
    }
    ctx->items[ctx->count].role = r;
    ctx->items[ctx->count].content = c;
    ctx->count++;
    return true;
}

void context_pop(ChatContext *ctx) {
    if (!ctx || ctx->count == 0) return;
    ctx->count--;
    free(ctx->items[ctx->count].role);
    free(ctx->items[ctx->count].content);
}

bool context_load(ChatContext *ctx, const char *filepath) {
    const char *path = filepath ? filepath : CONTEXT_FILE;
    if (!file_exists(path)) return true;

    char err[256];
    JsonValue *root = json_parse_file(path, err, sizeof(err));
    if (!root) {
        fprintf(stderr, "\033[33mWarning: Could not parse %s (%s). Starting empty.\033[0m\n", path, err);
        return false;
    }
    if (root->type == JSON_ARRAY) {
        for (size_t i = 0; i < root->u.array.count; i++) {
            JsonValue *item = root->u.array.items[i];
            if (item && item->type == JSON_OBJECT) {
                const char *r = json_object_get_string(item, "role");
                const char *c = json_object_get_string(item, "content");
                if (r && c) context_push(ctx, r, c);
            }
        }
    }
    json_free(root);
    return true;
}

bool context_save(const ChatContext *ctx, const char *filepath) {
    const char *path = filepath ? filepath : CONTEXT_FILE;
    JsonValue *arr = json_new_array();
    if (!arr) return false;
    for (size_t i = 0; i < ctx->count; i++) {
        JsonValue *m = json_new_object();
        json_object_set(m, "role", json_new_string(ctx->items[i].role));
        json_object_set(m, "content", json_new_string(ctx->items[i].content));
        json_array_push(arr, m);
    }
    bool ok = json_write_file(path, arr, true, 0644);
    json_free(arr);
    return ok;
}

bool context_clear(const char *filepath) {
    const char *path = filepath ? filepath : CONTEXT_FILE;
    if (!file_exists(path)) return true;
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fputs("[]\n", f);
    fclose(f);
    return true;
}

/* --- System prompt --- */

char *load_user_system_prompt(bool prefer_global, char **out_source_path) {
    if (out_source_path) *out_source_path = NULL;
    char *global_path = get_global_system_file();
    const char *first = prefer_global ? global_path : SYSTEM_FILE;
    const char *second = prefer_global ? SYSTEM_FILE : global_path;

    const char *chosen = NULL;
    if (first && file_exists(first)) chosen = first;
    else if (second && file_exists(second)) chosen = second;

    if (!chosen) {
        free(global_path);
        return NULL;
    }

    char *raw = read_whole_file(chosen);
    if (!raw) {
        free(global_path);
        return NULL;
    }
    char *s = raw;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;

    char *trimmed = len > 0 ? xstrndup(s, len) : NULL;
    if (trimmed && out_source_path) {
        *out_source_path = xstrdup(chosen);
    }
    free(raw);
    free(global_path);
    return trimmed;
}

char *compose_full_system_prompt(const char *user_prompt) {
    static const char HARNESS_RULES[] =
        "## AskGPT Harness Instructions\n\n"
        "You are running inside AskGPT (native C harness).\n"
        "Be competent, direct, honest, and careful.\n\n"
        "### Tool usage and verification\n"
        "- Use the available tools to perform requested actions instead of merely explaining how.\n"
        "- Inspect tool results and verify outcomes before claiming success.\n"
        "- Before overwriting an existing file with write_file, read it with read_file.\n"
        "- Do not read or modify .context.json or .system.txt unless the user explicitly asks.\n";

    StrBuf sb;
    sb_init(&sb);
    sb_append(&sb, HARNESS_RULES);
    if (user_prompt && *user_prompt) {
        sb_append(&sb, "\n---\n\n# USER SYSTEM INSTRUCTIONS\n\n");
        sb_append(&sb, user_prompt);
    }
    return sb_take(&sb);
}

/* --- Reasoning --- */

bool save_reasoning_file(const char *reasoning, const char *model, const char *filepath) {
    const char *path = filepath ? filepath : REASONING_FILE;
    time_t now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);

    JsonValue *obj = json_new_object();
    if (!obj) return false;
    json_object_set(obj, "timestamp", json_new_string(ts));
    json_object_set(obj, "model", json_new_string(model && *model ? model : "unknown"));
    json_object_set(obj, "reasoning", json_new_string(reasoning ? reasoning : ""));
    bool ok = json_write_file(path, obj, true, 0644);
    json_free(obj);
    return ok;
}

JsonValue *load_reasoning_file(const char *filepath) {
    const char *path = filepath ? filepath : REASONING_FILE;
    if (!file_exists(path)) return NULL;
    char err[128];
    return json_parse_file(path, err, sizeof(err));
}
