#include "tools.h"
#include "strbuf.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_CMD_OUTPUT 65536
#define MAX_READ_BYTES (256u * 1024u)

static char *normalize_path(const char *path) {
    if (!path || !*path) return NULL;
    char *resolved = realpath(path, NULL);
    if (resolved) return resolved;
    if (path[0] == '/') return xstrdup(path);
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd))) {
        StrBuf sb;
        sb_init(&sb);
        sb_appendf(&sb, "%s/%s", cwd, path);
        return sb_take(&sb);
    }
    return xstrdup(path);
}

void read_tracker_init(ReadTracker *rt) {
    rt->paths = NULL;
    rt->count = 0;
    rt->cap = 0;
}

void read_tracker_free(ReadTracker *rt) {
    if (!rt) return;
    for (size_t i = 0; i < rt->count; i++) {
        free(rt->paths[i]);
    }
    free(rt->paths);
    read_tracker_init(rt);
}

void read_tracker_mark(ReadTracker *rt, const char *path) {
    if (!rt || !path) return;
    char *norm = normalize_path(path);
    if (!norm) return;
    for (size_t i = 0; i < rt->count; i++) {
        if (strcmp(rt->paths[i], norm) == 0) {
            free(norm);
            return;
        }
    }
    if (rt->count == rt->cap) {
        size_t next = rt->cap ? rt->cap * 2 : 16;
        char **p = realloc(rt->paths, next * sizeof(char *));
        if (!p) {
            free(norm);
            return;
        }
        rt->paths = p;
        rt->cap = next;
    }
    rt->paths[rt->count++] = norm;
}

bool read_tracker_has(const ReadTracker *rt, const char *path) {
    if (!rt || !path) return false;
    char *norm = normalize_path(path);
    if (!norm) return false;
    bool found = false;
    for (size_t i = 0; i < rt->count; i++) {
        if (strcmp(rt->paths[i], norm) == 0) {
            found = true;
            break;
        }
    }
    free(norm);
    return found;
}

static JsonValue *make_prop(const char *type, const char *desc) {
    JsonValue *o = json_new_object();
    json_object_set(o, "type", json_new_string(type));
    json_object_set(o, "description", json_new_string(desc));
    return o;
}

static JsonValue *make_tool_def(const char *name,
                                const char *desc,
                                JsonValue *props,
                                const char **required,
                                size_t req_count) {
    JsonValue *fn = json_new_object();
    json_object_set(fn, "name", json_new_string(name));
    json_object_set(fn, "description", json_new_string(desc));

    JsonValue *params = json_new_object();
    json_object_set(params, "type", json_new_string("object"));
    json_object_set(params, "properties", props);
    if (req_count > 0) {
        JsonValue *req = json_new_array();
        for (size_t i = 0; i < req_count; i++) {
            json_array_push(req, json_new_string(required[i]));
        }
        json_object_set(params, "required", req);
    }
    json_object_set(fn, "parameters", params);

    JsonValue *wrap = json_new_object();
    json_object_set(wrap, "type", json_new_string("function"));
    json_object_set(wrap, "function", fn);
    return wrap;
}

JsonValue *tools_build_openai_schema(void) {
    JsonValue *arr = json_new_array();

    /* execute_command */
    {
        JsonValue *props = json_new_object();
        json_object_set(props, "command", make_prop("string", "The exact shell command line to execute"));
        json_object_set(props, "explanation", make_prop("string", "Brief explanation of what the command does"));
        const char *req[] = {"command"};
        json_array_push(arr, make_tool_def(
            "execute_command",
            "Execute a shell command on the local system (with user confirmation).",
            props, req, 1));
    }

    /* read_file */
    {
        JsonValue *props = json_new_object();
        json_object_set(props, "filePath", make_prop("string", "Relative or absolute file path to read"));
        json_object_set(props, "startLine", make_prop("number", "Starting line number (1-indexed)"));
        json_object_set(props, "endLine", make_prop("number", "Ending line number (1-indexed)"));
        const char *req[] = {"filePath"};
        json_array_push(arr, make_tool_def(
            "read_file",
            "Read the contents of a local file at the specified path.",
            props, req, 1));
    }

    /* write_file */
    {
        JsonValue *props = json_new_object();
        json_object_set(props, "filePath", make_prop("string", "Relative or absolute file path to write"));
        json_object_set(props, "content", make_prop("string", "The exact content to write to the file"));
        json_object_set(props, "append", make_prop("boolean", "Append to existing file instead of overwriting"));
        const char *req[] = {"filePath", "content"};
        json_array_push(arr, make_tool_def(
            "write_file",
            "Write content to a file. Must read_file an existing file before overwriting it.",
            props, req, 2));
    }

    /* list_files */
    {
        JsonValue *props = json_new_object();
        json_object_set(props, "path", make_prop("string", "Directory path to list (default '.')"));
        json_object_set(props, "maxDepth", make_prop("number", "Maximum recursion depth (1-5, default 3)"));
        json_array_push(arr, make_tool_def(
            "list_files",
            "List files and directories under a path.",
            props, NULL, 0));
    }

    return arr;
}

void tools_print_list(void) {
    printf("\033[36m\nAvailable Built-in Tools:\033[0m\n");
    printf(" - \033[32mexecute_command\033[0m: Execute a shell command (with [y/N] confirmation)\n");
    printf(" - \033[32mread_file\033[0m:       Read local file contents (with optional startLine/endLine)\n");
    printf(" - \033[32mwrite_file\033[0m:      Write or append to a file (requires read_file before overwrite)\n");
    printf(" - \033[32mlist_files\033[0m:      List files and directories under a path\n");
}

static bool confirm_action(const char *prompt, bool auto_approve) {
    if (auto_approve) return true;
    FILE *tty = fopen("/dev/tty", "r+");
    if (!tty) {
        fprintf(stderr, "\033[33m[No TTY available for confirmation; rejecting]\033[0m\n");
        return false;
    }
    fprintf(tty, "%s \033[1m[y/N]\033[0m ", prompt);
    fflush(tty);
    char buf[64] = "";
    bool ok = false;
    if (fgets(buf, sizeof(buf), tty)) {
        char c = (char)tolower((unsigned char)buf[0]);
        ok = (c == 'y');
    }
    fclose(tty);
    return ok;
}

static char *run_bash_tool(const JsonValue *args, bool auto_approve) {
    const char *cmd = json_object_get_string(args, "command");
    if (!cmd) cmd = json_object_get_string(args, "cmd");
    if (!cmd) cmd = json_object_get_string(args, "script");
    const char *expl = json_object_get_string(args, "explanation");

    if (!cmd || !*cmd) {
        JsonValue *res = json_new_object();
        json_object_set(res, "exitCode", json_new_number(1));
        json_object_set(res, "error", json_new_string("Missing 'command' argument"));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    printf("\033[33m[Command]\033[0m %s\n", cmd);
    if (expl && *expl) {
        printf("\033[2m  Reason: %s\033[0m\n", expl);
    }
    if (!confirm_action("Run this command?", auto_approve)) {
        printf("\033[33m[Tool execute_command rejected]\033[0m\n");
        JsonValue *res = json_new_object();
        json_object_set(res, "exitCode", json_new_number(-1));
        json_object_set(res, "rejected", json_new_bool(true));
        json_object_set(res, "stderr", json_new_string("Rejected by user"));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    int out_pipe[2];
    int err_pipe[2];
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0) {
        JsonValue *res = json_new_object();
        json_object_set(res, "exitCode", json_new_number(1));
        json_object_set(res, "error", json_new_string("pipe() failed"));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        JsonValue *res = json_new_object();
        json_object_set(res, "exitCode", json_new_number(1));
        json_object_set(res, "error", json_new_string("fork() failed"));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    if (pid == 0) {
        close(out_pipe[0]);
        close(err_pipe[0]);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[1]);
        close(err_pipe[1]);
        const char *argv[] = {"/bin/sh", "-c", cmd, NULL};
        execv("/bin/sh", (char *const *)argv);
        _exit(127);
    }

    close(out_pipe[1]);
    close(err_pipe[1]);

    StrBuf sb_out, sb_err;
    sb_init(&sb_out);
    sb_init(&sb_err);

    struct pollfd pfds[2] = {
        { .fd = out_pipe[0], .events = POLLIN, .revents = 0 },
        { .fd = err_pipe[0], .events = POLLIN, .revents = 0 }
    };

    int open_fds = 2;
    while (open_fds > 0) {
        int pr = poll(pfds, 2, -1);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        for (int i = 0; i < 2; i++) {
            if (pfds[i].fd < 0) continue;
            if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                char buf[4096];
                ssize_t n = read(pfds[i].fd, buf, sizeof(buf));
                if (n > 0) {
                    StrBuf *dst = (i == 0) ? &sb_out : &sb_err;
                    if (dst->len < MAX_CMD_OUTPUT) {
                        size_t room = MAX_CMD_OUTPUT - dst->len;
                        size_t take = (size_t)n < room ? (size_t)n : room;
                        sb_append_n(dst, buf, take);
                    }
                } else if (n == 0 || (n < 0 && errno != EINTR)) {
                    close(pfds[i].fd);
                    pfds[i].fd = -1;
                    open_fds--;
                }
            }
        }
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1);

    if (exit_code == 0) {
        printf("\033[2m[Tool execute_command completed]\033[0m\n");
    } else {
        printf("\033[31m[Tool execute_command failed (exit %d)]\033[0m\n", exit_code);
    }

    JsonValue *res = json_new_object();
    json_object_set(res, "exitCode", json_new_number(exit_code));
    json_object_set(res, "stdout", json_new_string(sb_out.data ? sb_out.data : ""));
    json_object_set(res, "stderr", json_new_string(sb_err.data ? sb_err.data : ""));
    sb_free(&sb_out);
    sb_free(&sb_err);
    char *s = json_stringify(res, false);
    json_free(res);
    return s;
}

static char *run_read_file_tool(const JsonValue *args, ReadTracker *rt) {
    const char *fpath = json_object_get_string(args, "filePath");
    if (!fpath) fpath = json_object_get_string(args, "path");
    if (!fpath) fpath = json_object_get_string(args, "file");

    if (!fpath || !*fpath) {
        JsonValue *res = json_new_object();
        json_object_set(res, "success", json_new_bool(false));
        json_object_set(res, "error", json_new_string("Missing 'filePath' argument"));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    FILE *f = fopen(fpath, "rb");
    if (!f) {
        JsonValue *res = json_new_object();
        json_object_set(res, "success", json_new_bool(false));
        json_object_set(res, "error", json_new_string(strerror(errno)));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    StrBuf raw;
    sb_init(&raw);
    char buf[4096];
    size_t n;
    bool truncated = false;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (raw.len + n > MAX_READ_BYTES) {
            size_t room = MAX_READ_BYTES - raw.len;
            if (room > 0) sb_append_n(&raw, buf, room);
            truncated = true;
            break;
        }
        sb_append_n(&raw, buf, n);
    }
    fclose(f);

    read_tracker_mark(rt, fpath);

    int start_line = (int)json_object_get_number(args, "startLine", 1);
    int end_line = (int)json_object_get_number(args, "endLine", 0);
    if (start_line < 1) start_line = 1;

    const char *text = raw.data ? raw.data : "";
    StrBuf slice;
    sb_init(&slice);
    int line_no = 1;
    const char *p = text;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p + 1) : strlen(p);
        if (line_no >= start_line && (end_line <= 0 || line_no <= end_line)) {
            sb_append_n(&slice, p, len);
        }
        if (end_line > 0 && line_no >= end_line) {
            /* Count remaining lines for totalLines */
        }
        line_no++;
        p += len;
    }
    int total_lines = line_no - 1;
    if (total_lines == 0 && raw.len > 0) total_lines = 1;

    printf("\033[2m[Tool read_file completed: %s]\033[0m\n", fpath);

    JsonValue *res = json_new_object();
    json_object_set(res, "success", json_new_bool(true));
    json_object_set(res, "path", json_new_string(fpath));
    json_object_set(res, "totalLines", json_new_number(total_lines));
    if (truncated) json_object_set(res, "truncated", json_new_bool(true));
    json_object_set(res, "content", json_new_string(slice.data ? slice.data : ""));
    sb_free(&slice);
    sb_free(&raw);
    char *s = json_stringify(res, false);
    json_free(res);
    return s;
}

static bool mkdir_parents(const char *filepath) {
    const char *slash = strrchr(filepath, '/');
    if (!slash || slash == filepath) return true;
    char *dir = xstrndup(filepath, (size_t)(slash - filepath));
    if (!dir) return false;
    for (char *p = dir + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
                free(dir);
                return false;
            }
            *p = '/';
        }
    }
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        free(dir);
        return false;
    }
    free(dir);
    return true;
}

static char *run_write_file_tool(const JsonValue *args, bool auto_approve, ReadTracker *rt) {
    const char *fpath = json_object_get_string(args, "filePath");
    if (!fpath) fpath = json_object_get_string(args, "path");
    if (!fpath) fpath = json_object_get_string(args, "file");
    const char *content = json_object_get_string(args, "content");
    bool append = json_object_get_bool(args, "append", false);

    if (!fpath || !*fpath || !content) {
        JsonValue *res = json_new_object();
        json_object_set(res, "success", json_new_bool(false));
        json_object_set(res, "error", json_new_string("Missing 'filePath' or 'content'"));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    struct stat st;
    bool exists = (stat(fpath, &st) == 0);
    if (exists && !append && !read_tracker_has(rt, fpath)) {
        printf("\033[31m[Tool write_file blocked: must read_file before overwriting %s]\033[0m\n", fpath);
        JsonValue *res = json_new_object();
        json_object_set(res, "success", json_new_bool(false));
        json_object_set(res, "error", json_new_string("You must call read_file on an existing file before overwriting it."));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    size_t clen = strlen(content);
    printf("\033[33m[%s]\033[0m %s (%zu bytes)\n", append ? "Append" : (exists ? "Overwrite" : "Create"), fpath, clen);
    if (!confirm_action("Apply file write?", auto_approve)) {
        printf("\033[33m[Tool write_file rejected]\033[0m\n");
        JsonValue *res = json_new_object();
        json_object_set(res, "success", json_new_bool(false));
        json_object_set(res, "rejected", json_new_bool(true));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    if (!mkdir_parents(fpath)) {
        JsonValue *res = json_new_object();
        json_object_set(res, "success", json_new_bool(false));
        json_object_set(res, "error", json_new_string("Failed to create parent directories"));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }

    FILE *f = fopen(fpath, append ? "ab" : "wb");
    if (!f) {
        JsonValue *res = json_new_object();
        json_object_set(res, "success", json_new_bool(false));
        json_object_set(res, "error", json_new_string(strerror(errno)));
        char *s = json_stringify(res, false);
        json_free(res);
        return s;
    }
    fwrite(content, 1, clen, f);
    fclose(f);

    read_tracker_mark(rt, fpath);
    printf("\033[2m[Tool write_file completed: %s]\033[0m\n", fpath);

    JsonValue *res = json_new_object();
    json_object_set(res, "success", json_new_bool(true));
    json_object_set(res, "path", json_new_string(fpath));
    json_object_set(res, "bytesWritten", json_new_number((double)clen));
    char *s = json_stringify(res, false);
    json_free(res);
    return s;
}

static void list_dir_rec(const char *dir, int depth, int max_depth, JsonValue *arr, size_t *count) {
    if (depth > max_depth || *count >= 200) return;
    DIR *d = opendir(dir);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *count < 200) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (strcmp(ent->d_name, ".git") == 0 || strcmp(ent->d_name, "node_modules") == 0) continue;

        StrBuf full;
        sb_init(&full);
        if (strcmp(dir, ".") == 0) {
            sb_append(&full, ent->d_name);
        } else {
            sb_appendf(&full, "%s/%s", dir, ent->d_name);
        }
        char *p = sb_take(&full);
        if (!p) continue;

        struct stat st;
        bool is_dir = (lstat(p, &st) == 0 && S_ISDIR(st.st_mode));
        if (is_dir) {
            StrBuf dstr;
            sb_init(&dstr);
            sb_appendf(&dstr, "%s/", p);
            char *ds = sb_take(&dstr);
            if (ds) {
                json_array_push(arr, json_new_string(ds));
                free(ds);
            }
            (*count)++;
            list_dir_rec(p, depth + 1, max_depth, arr, count);
        } else {
            json_array_push(arr, json_new_string(p));
            (*count)++;
        }
        free(p);
    }
    closedir(d);
}

static char *run_list_files_tool(const JsonValue *args) {
    const char *path = json_object_get_string(args, "path");
    if (!path || !*path) path = ".";
    double md = json_object_get_number(args, "maxDepth", 3);
    int max_depth = (int)md;
    if (max_depth < 1) max_depth = 1;
    if (max_depth > 5) max_depth = 5;

    JsonValue *entries = json_new_array();
    size_t count = 0;
    list_dir_rec(path, 1, max_depth, entries, &count);

    printf("\033[2m[Tool list_files completed: %zu entries]\033[0m\n", count);

    JsonValue *res = json_new_object();
    json_object_set(res, "path", json_new_string(path));
    json_object_set(res, "entries", entries);
    char *s = json_stringify(res, false);
    json_free(res);
    return s;
}

char *tools_execute(const char *name,
                    const char *args_json,
                    bool auto_approve,
                    ReadTracker *rt) {
    char err[128];
    JsonValue *args = json_parse(args_json && *args_json ? args_json : "{}", err, sizeof(err));
    if (!args || args->type != JSON_OBJECT) {
        json_free(args);
        args = json_new_object();
    }

    char *out = NULL;
    if (strcmp(name, "execute_command") == 0) {
        out = run_bash_tool(args, auto_approve);
    } else if (strcmp(name, "read_file") == 0) {
        out = run_read_file_tool(args, rt);
    } else if (strcmp(name, "write_file") == 0) {
        out = run_write_file_tool(args, auto_approve, rt);
    } else if (strcmp(name, "list_files") == 0) {
        out = run_list_files_tool(args);
    } else {
        JsonValue *res = json_new_object();
        json_object_set(res, "error", json_new_string("Unknown tool"));
        out = json_stringify(res, false);
        json_free(res);
    }

    json_free(args);
    return out;
}
