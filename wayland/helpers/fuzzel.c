#define _XOPEN_SOURCE 700

#include <errno.h>
#include <locale.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

static void
die(const char *message)
{
    perror(message);
    exit(EXIT_FAILURE);
}

static char *
join(const char *prefix, const char *suffix)
{
    size_t length = strlen(prefix) + strlen(suffix) + 1;
    char *result = malloc(length);

    if (!result)
        die("fuzzel helper: malloc");
    snprintf(result, length, "%s%s", prefix, suffix);
    return result;
}

static bool
same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static char *
find_fuzzel(const char *self)
{
    struct stat helper, launcher;
    const char *path = getenv("PATH");
    char *location = realpath("/proc/self/exe", NULL);
    char *launcher_path;
    bool has_launcher;

    if (!location)
        location = realpath(self, NULL);
    if (!location || stat(location, &helper) < 0)
        die("fuzzel helper: identify executable");
    *strrchr(location, '/') = '\0';
    launcher_path = join(location, "/fuzzel");
    has_launcher = stat(launcher_path, &launcher) == 0;
    free(launcher_path);
    free(location);
    if (!path)
        path = "/usr/local/bin:/usr/bin:/bin";

    /* PATH can lead back to the helper or to the launcher beside it. */
    while (path) {
        const char *next = strchr(path, ':');
        size_t length = next ? (size_t)(next - path) : strlen(path);
        char *entry = length ? strndup(path, length) : strdup(".");
        char *candidate;
        struct stat info;

        if (!entry)
            die("fuzzel helper: strdup");
        candidate = join(entry, "/fuzzel");
        free(entry);
        path = next ? next + 1 : NULL;
        if (stat(candidate, &info) == 0 && S_ISREG(info.st_mode)
                && !same_file(&info, &helper)
                && (!has_launcher || !same_file(&info, &launcher))
                && access(candidate, X_OK) == 0)
            return candidate;
        free(candidate);
    }
    errno = ENOENT;
    die("fuzzel helper: find fuzzel on PATH");
    return NULL;
}

static bool
option_is(const char *arg, const char *name)
{
    size_t length = strlen(name);

    return strncmp(arg, name, length) == 0 && (arg[length] == '\0' || arg[length] == '=');
}

static size_t
columns(const char *text, size_t length, bool trim)
{
    mbstate_t state = {0};
    size_t width = 0, visible = 0, position = 0;

    while (length) {
        wchar_t ch;
        size_t consumed = mbrtowc(&ch, text, length, &state);
        int cells;

        if (consumed == (size_t)-1 || consumed == (size_t)-2) {
            memset(&state, 0, sizeof(state));
            ch = L'\uFFFD';
            consumed = 1;
        } else if (consumed == 0) {
            consumed = 1;
        }

        if (ch == L'\t') {
            cells = 8 - (int)(position % 8);
            position += (size_t)cells;
        } else {
            cells = ch ? wcwidth(ch) : 1;
            if (cells < 0)
                cells = 1;
            position++;
        }
        width += (size_t)cells;
        if (!iswspace(ch) && ch != L'\u00A0' && ch != L'\u0085' && ch != L'\u202F')
            visible = width;
        text += consumed;
        length -= consumed;
    }
    return trim ? visible : width;
}

static size_t
prepare_input(int separator)
{
    FILE *input = tmpfile();
    char *line = NULL;
    size_t capacity = 0, width = 0;
    ssize_t length;

    if (!input)
        die("fuzzel helper: temporary input file");

    /* Use the original bytes for selection and only measure the display text. */
    while ((length = getdelim(&line, &capacity, separator, stdin)) >= 0) {
        size_t size = (size_t)length;
        size_t entry_width;

        if (fwrite(line, 1, size, input) != size)
            die("fuzzel helper: write menu input");
        if (size && (unsigned char)line[size - 1] == separator)
            size--;
        entry_width = columns(line, size, true);
        if (entry_width > width)
            width = entry_width;
    }
    free(line);
    if (ferror(stdin))
        die("fuzzel helper: read menu input");

    /* Fuzzel also accepts a file on stdin, so the helper can exec it directly. */
    if (fseek(input, 0, SEEK_SET) != 0 || dup2(fileno(input), STDIN_FILENO) < 0)
        die("fuzzel helper: redirect menu input");
    if (fileno(input) != STDIN_FILENO)
        fclose(input);
    return width;
}

int
main(int argc, char **argv)
{
    const char *output = getenv("DWL_MENU_OUTPUT");
    const char *prompt = "> ";
    const char *placeholder = "";
    bool dmenu = false, dmenu0 = false, prompt_only = false;
    bool hide_prompt = false, show_prompt = false, minimal_lines = false;
    bool pad_width = false;
    bool list_menu;
    char width_arg[48];
    char **args = calloc((size_t)argc + 9, sizeof(*args));
    size_t count = 0;

    if (!args)
        die("fuzzel helper: calloc");
    args[count++] = find_fuzzel(argv[0]);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--dmenu") == 0)
            dmenu = true;
        if (strcmp(argv[i], "--dmenu0") == 0)
            dmenu0 = true;
        if (option_is(argv[i], "--prompt-only"))
            prompt_only = true;
    }
    list_menu = (dmenu || dmenu0) && !prompt_only;

    for (int i = 1; i < argc; i++) {
        char *arg = argv[i];
        bool width_option = option_is(arg, "-w") || option_is(arg, "--width");
        bool prompt_option = option_is(arg, "-p") || option_is(arg, "--prompt");
        bool placeholder_option = option_is(arg, "--placeholder");

        /* dmenu-bluetooth requests Fuzzel's default case-insensitive matching. */
        if (strcmp(arg, "-i") == 0)
            continue;
        if (strcmp(arg, "--pad-width") == 0) {
            pad_width = true;
            continue;
        }
        if (width_option || prompt_option || placeholder_option) {
            char *value = strchr(arg, '=');
            bool separate = value == NULL;

            if (separate && ++i == argc) {
                fprintf(stderr, "fuzzel helper: missing value for %s\n", arg);
                return EXIT_FAILURE;
            }
            value = separate ? argv[i] : value + 1;
            if (width_option && list_menu)
                continue;
            if (prompt_option)
                prompt = value;
            if (placeholder_option)
                placeholder = value;
            args[count++] = arg;
            if (separate)
                args[count++] = value;
            continue;
        }

        hide_prompt |= strcmp(arg, "--hide-prompt") == 0;
        show_prompt |= strcmp(arg, "--override=main.hide-prompt=no") == 0;
        minimal_lines |= strcmp(arg, "--minimal-lines") == 0;
        args[count++] = arg;
    }

    if (output && *output) {
        const char *anchor = getenv("DWL_MENU_ANCHOR");
        const char *margin = getenv("DWL_MENU_MARGIN");

        args[count++] = "--override=main.namespace=dwl-status-menu";
        args[count++] = join("--override=main.output=", output);
        args[count++] = join("--anchor=", anchor ? anchor : "top-right");
        args[count++] = join("--x-margin=", margin ? margin : "0");
        args[count++] = "--y-margin=0";
    }
    if (list_menu) {
        size_t width, input_width;

        if (!setlocale(LC_CTYPE, "C.UTF-8"))
            setlocale(LC_CTYPE, "");
        width = prepare_input(dmenu0 ? '\0' : '\n');
        if (width && !hide_prompt && !show_prompt) {
            args[count++] = "--hide-prompt";
            hide_prompt = true;
        }
        if (!hide_prompt) {
            input_width = columns(placeholder, strlen(placeholder), true);
            input_width = columns(prompt, strlen(prompt), false) + (input_width ? input_width : 1);
            if (input_width > width)
                width = input_width;
        }
        if (!minimal_lines)
            args[count++] = "--minimal-lines";
        /* Leave a column of room when an exact fit clips the rendered text. */
        if (pad_width)
            width++;
        snprintf(width_arg, sizeof(width_arg), "--width=%zu", width ? width : 1);
        args[count++] = width_arg;
    }

    execv(args[0], args);
    die("fuzzel helper: exec fuzzel");
}
