#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>

static char **paths = NULL;
static int path_count = 0;

/* Prints the required shell error message to stderr. */
static void print_error(void) {
    char error_message[30] = "An error has occurred\n";
    write(STDERR_FILENO, error_message, strlen(error_message));
}

/* Removes spaces, tabs and newlines from the beginning and end of a string. */
static char *trim(char *str) {
    while (*str == ' ' || *str == '\t' || *str == '\n') {
        str++;
    }

    if (*str == '\0') {
        return str;
    }

    char *end = str + strlen(str) - 1;
    while (end > str && (*end == ' ' || *end == '\t' || *end == '\n')) {
        *end = '\0';
        end--;
    }

    return str;
}

/* Frees the current shell path. */
static void free_paths(void) {
    for (int i = 0; i < path_count; i++) {
        free(paths[i]);
    }
    free(paths);
    paths = NULL;
    path_count = 0;
}

/* Replaces the old path with a new one. */
static void set_paths(char **argv, int argc) {
    free_paths();

    path_count = argc - 1;
    if (path_count <= 0) {
        paths = NULL;
        path_count = 0;
        return;
    }

    paths = malloc(sizeof(char *) * (size_t)path_count);
    if (paths == NULL) {
        print_error();
        exit(1);
    }

    for (int i = 0; i < path_count; i++) {
        paths[i] = strdup(argv[i + 1]);
        if (paths[i] == NULL) {
            print_error();
            exit(1);
        }
    }
}

/* Splits a command into arguments. */
static char **parse_args(char *text, int *argc_out) {
    int capacity = 10;
    int count = 0;
    char **argv = malloc(sizeof(char *) * (size_t)capacity);

    if (argv == NULL) {
        print_error();
        exit(1);
    }

    char *saveptr = NULL;
    char *token = strtok_r(text, " \t\n", &saveptr);

    while (token != NULL) {
        if (count >= capacity - 1) {
            capacity *= 2;
            char **new_argv = realloc(argv, sizeof(char *) * (size_t)capacity);

            if (new_argv == NULL) {
                free(argv);
                print_error();
                exit(1);
            }

            argv = new_argv;
        }

        argv[count] = token;
        count++;
        token = strtok_r(NULL, " \t\n", &saveptr);
    }

    argv[count] = NULL;
    *argc_out = count;

    return argv;
}

/* Searches for an executable from the shell path. */
static char *find_executable(char *command) {
    for (int i = 0; i < path_count; i++) {
        size_t len = strlen(paths[i]) + strlen(command) + 2;
        char *full_path = malloc(len);

        if (full_path == NULL) {
            print_error();
            exit(1);
        }

        snprintf(full_path, len, "%s/%s", paths[i], command);

        if (access(full_path, X_OK) == 0) {
            return full_path;
        }

        free(full_path);
    }

    return NULL;
}

typedef struct Command {
    char **argv;
    int argc;
    char *output_file;
} Command;

/* Parses one command and possible output redirection. */
static int parse_command(char *command_text, Command *cmd) {
    cmd->argv = NULL;
    cmd->argc = 0;
    cmd->output_file = NULL;

    int redirection_count = 0;

    for (char *p = command_text; *p != '\0'; p++) {
        if (*p == '>') {
            redirection_count++;
        }
    }

    if (redirection_count > 1) {
        print_error();
        return -1;
    }

    if (redirection_count == 1) {
        char *symbol = strchr(command_text, '>');
        *symbol = '\0';

        char *left = trim(command_text);
        char *right = trim(symbol + 1);

        if (*left == '\0' || *right == '\0') {
            print_error();
            return -1;
        }

        int file_argc = 0;
        char **file_argv = parse_args(right, &file_argc);

        if (file_argc != 1) {
            free(file_argv);
            print_error();
            return -1;
        }

        cmd->output_file = file_argv[0];
        free(file_argv);

        cmd->argv = parse_args(left, &cmd->argc);
    } else {
        char *clean = trim(command_text);

        if (*clean == '\0') {
            return 0;
        }

        cmd->argv = parse_args(clean, &cmd->argc);
    }

    if (cmd->argc == 0) {
        free(cmd->argv);
        print_error();
        return -1;
    }

    return 1;
}

/* Handles built-in shell commands: exit, cd and path. */
static int handle_builtin(Command *cmd) {
    if (strcmp(cmd->argv[0], "exit") == 0) {
        if (cmd->argc != 1) {
            print_error();
            return 1;
        }

        exit(0);
    }

    if (strcmp(cmd->argv[0], "cd") == 0) {
        if (cmd->argc != 2) {
            print_error();
            return 1;
        }

        if (chdir(cmd->argv[1]) != 0) {
            print_error();
        }

        return 1;
    }

    if (strcmp(cmd->argv[0], "path") == 0) {
        set_paths(cmd->argv, cmd->argc);
        return 1;
    }

    return 0;
}

/* Forks a child process and executes an external command. */
static pid_t launch_command(Command *cmd) {
    char *executable = find_executable(cmd->argv[0]);

    if (executable == NULL) {
        print_error();
        return -1;
    }

    pid_t pid = fork();

    if (pid < 0) {
        free(executable);
        print_error();
        return -1;
    }

    if (pid == 0) {
        if (cmd->output_file != NULL) {
            int fd = open(cmd->output_file, O_WRONLY | O_CREAT | O_TRUNC, 0666);

            if (fd < 0) {
                print_error();
                exit(1);
            }

            if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
                close(fd);
                print_error();
                exit(1);
            }

            close(fd);
        }

        execv(executable, cmd->argv);
        print_error();
        exit(1);
    }

    free(executable);
    return pid;
}

int main(int argc, char *argv[]) {
    FILE *input = stdin;
    int interactive = 1;

    if (argc > 2) {
        print_error();
        exit(1);
    }

    if (argc == 2) {
        input = fopen(argv[1], "r");

        if (input == NULL) {
            print_error();
            exit(1);
        }

        interactive = 0;
    }

    paths = malloc(sizeof(char *));

    if (paths == NULL) {
        print_error();
        exit(1);
    }

    paths[0] = strdup("/bin");

    if (paths[0] == NULL) {
        print_error();
        exit(1);
    }

    path_count = 1;

    char *line = NULL;
    size_t len = 0;

    while (1) {
        if (interactive) {
            printf("wish> ");
            fflush(stdout);
        }

        if (getline(&line, &len, input) == -1) {
            break;
        }

        char *clean_line = trim(line);

        if (*clean_line == '\0') {
            continue;
        }

        int pid_capacity = 10;
        int pid_count = 0;
        pid_t *pids = malloc(sizeof(pid_t) * (size_t)pid_capacity);

        if (pids == NULL) {
            print_error();
            exit(1);
        }

        char *saveptr = NULL;
        char *part = strtok_r(clean_line, "&", &saveptr);

        while (part != NULL) {
            char *command_text = trim(part);

            if (*command_text != '\0') {
                Command cmd;
                int parsed = parse_command(command_text, &cmd);

                if (parsed == 1) {
                    if (!handle_builtin(&cmd)) {
                        pid_t pid = launch_command(&cmd);

                        if (pid > 0) {
                            if (pid_count >= pid_capacity) {
                                pid_capacity *= 2;
                                pid_t *new_pids = realloc(pids, sizeof(pid_t) * (size_t)pid_capacity);

                                if (new_pids == NULL) {
                                    free(pids);
                                    print_error();
                                    exit(1);
                                }

                                pids = new_pids;
                            }

                            pids[pid_count] = pid;
                            pid_count++;
                        }
                    }

                    free(cmd.argv);
                }
            }

            part = strtok_r(NULL, "&", &saveptr);
        }

        for (int i = 0; i < pid_count; i++) {
            waitpid(pids[i], NULL, 0);
        }

        free(pids);
    }

    free(line);

    if (input != stdin) {
        fclose(input);
    }

    free_paths();

    return 0;
}