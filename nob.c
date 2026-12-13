#define NOB_IMPLEMENTATION
#define NOB_STRIP_PREFIX
#include "nob.h"

#define MAP_H_N 16

static Cmd cmd = {0};

static void sel(void) {
    cmd_append(&cmd, "./sel.c", "-o", "sel");
}

static void flags(void) {
    cmd_append(&cmd, "-Wall", "-Wextra", "-Werror");
    cmd_append(&cmd, "-Wno-unused-parameter", "-Wno-discarded-qualifiers");
    // cmd_append(&cmd, "-fsanitize=address");
}

static void debug_flags(void) {
    cmd_append(&cmd, "-ggdb");
    cmd_append(&cmd, "-O0");
}

static void deps(void) {
    cmd_append(&cmd, "-I.");
    cmd_append(&cmd, "-lm");
}

static void begin_build(void) {
   cmd_append(&cmd, "cc");
   flags();
}

static void close_build(void) {
    deps();
}

static bool build(int argc, char **argv) {
    if (argc == 1 && strcmp(argv[0], "-h") == 0) {
        nob_log(ERROR, "build:");
        nob_log(ERROR, "    builds the project to './main'");
        nob_log(ERROR, "    `./nob build -d` builds an executable for debugging");
        return false;
    }
    begin_build();
    if (argc == 1 && strcmp(argv[0], "-d") == 0) {
        debug_flags();
    }
    sel();
    close_build();
    if (!cmd_run(&cmd)) return false;
    return true;
}

static bool run(int argc, char **argv) {
    if (argc == 1 && strcmp(argv[0], "-h") == 0) {
        nob_log(ERROR, "run [args]:");
        nob_log(ERROR, "    runs the 'build' task and then executes './main [args]'");
        return false;
    }
    if (!build(0, NULL)) return false;
    cmd_append(&cmd, "./sel");
    da_append_many(&cmd, argv, argc);
    if (!cmd_run(&cmd)) return false;
    return true;
}

static bool help(int argc, char **argv);

typedef struct {
    const char *name;
    bool (*task)(int argc, char **argv);
} Task;

static Task tasks[] = {
    {"run", run},
    {"build", build},
    {"help", help},
};

static bool help(int argc, char **argv) {
    if (argc == 1 && strcmp(argv[0], "-h") == 0) {
        nob_log(ERROR, "help:");
        nob_log(ERROR, "    prints this help screen");
        return false;
    }
    nob_log(ERROR, "Commands");
    char *args[] = {"-h"};
    for (size_t i = 0; i < ARRAY_LEN(tasks); i++) {
        tasks[i].task(1, args);
    }
    return false;
}

int main(int argc, char **argv) {
    NOB_GO_REBUILD_URSELF(argc, argv);
    argc--; argv++;
    if (argc == 0) return help(argc, argv) ? 0 : 1;
    const char *task = argv[0];
    argc--; argv++;
    for (size_t i = 0; i < ARRAY_LEN(tasks); i++) {
        if (strcmp(tasks[i].name, task) == 0) {
            return tasks[i].task(argc, argv) ? 0 : 1;
        }
    }
    return help(argc, argv) ? 0 : 1;
}
