#ifndef ASKGPT_CONFIG_H
#define ASKGPT_CONFIG_H

#include "json.h"

#include <stdbool.h>
#include <stddef.h>

#define ASKGPT_VERSION "3.0.0-c"
#define CONTEXT_FILE   ".context.json"
#define SYSTEM_FILE    ".system.txt"
#define REASONING_FILE ".reasoning.json"
#define DEFAULT_MAX_STEPS 50

typedef struct {
    char *provider;       /* "openai", "groq", "ollama", "openrouter", "custom" */
    char *model;
    char *api_key;
    char *base_url;       /* Resolved OpenAI-compatible base URL (without trailing slash) */
    bool thinking_visible;
    bool auto_approve;
    int max_steps;
    int max_tokens;
    JsonValue *provider_options; /* Optional extra JSON object merged into request */
    char *loaded_path;
} AskGptConfig;

typedef struct {
    char *role;
    char *content;
} ChatMessage;

typedef struct {
    ChatMessage *items;
    size_t count;
    size_t cap;
} ChatContext;

void load_dotenv_files(void);

char *get_global_config_dir(void);
char *get_global_config_file(void);
char *get_global_system_file(void);

const char *default_base_url_for_provider(const char *provider);
const char *default_model_for_provider(const char *provider);
const char *preset_env_var_for_provider(const char *provider);
const char *resolve_env_api_key_for_provider(const char *provider);
bool config_is_known_preset(const char *provider);
bool config_apply_cli_overrides(AskGptConfig *cfg,
                                const char *opt_provider,
                                const char *opt_model,
                                const char *opt_base_url,
                                bool opt_yolo,
                                bool opt_think);

AskGptConfig *config_load(const char *custom_path);
AskGptConfig *config_run_wizard(void);
bool config_save(const AskGptConfig *cfg, const char *dest_path);
void config_free(AskGptConfig *cfg);

/* Context (.context.json) */
void context_init(ChatContext *ctx);
void context_free(ChatContext *ctx);
bool context_push(ChatContext *ctx, const char *role, const char *content);
void context_pop(ChatContext *ctx);
bool context_load(ChatContext *ctx, const char *filepath);
bool context_save(const ChatContext *ctx, const char *filepath);
bool context_clear(const char *filepath);

/* System prompt (.system.txt) */
char *load_user_system_prompt(bool prefer_global, char **out_source_path);
char *compose_full_system_prompt(const char *user_prompt);

/* Reasoning (.reasoning.json) */
bool save_reasoning_file(const char *reasoning, const char *model, const char *filepath);
JsonValue *load_reasoning_file(const char *filepath);

#endif /* ASKGPT_CONFIG_H */
