/*
 * runtool.c: test driver for the xpath3 command-line tool
 *
 *     runtool PROGRAM CASE-FILE DATA-DIRECTORY WORK-DIRECTORY
 *
 * runs PROGRAM, the xpath3 tool, as the case file says, in
 * DATA-DIRECTORY, so that the case names its documents relative to it,
 * and passes if the exit status and the output are the expected ones.
 * The expression is written to a file in WORK-DIRECTORY and passed with
 * -f, so that it never goes through the shell's quoting, which differs
 * between /bin/sh and cmd.exe; standard error goes to a file there too.
 * The directories and the program must be absolute paths.
 *
 * A case file has one "key: value" line per setting, and lines starting
 * with '#' are comments:
 *
 *     args: ARG...           arguments before the expression, split at
 *                            spaces
 *     expr: EXPRESSION       the expression, passed with -f
 *     files: FILE...         the documents, after the expression
 *     stdin: FILE            a document to give on standard input
 *     env: NAME=VALUE        set the environment variable NAME for the
 *                            program, up to MAX_ENV of them; \xHH in
 *                            VALUE is the byte HH, so that a value
 *                            needn't be UTF-8. POSIX only: Windows
 *                            gives programs its UTF-16 environment,
 *                            where bytes have no fixed meaning, so a
 *                            case with env is skipped there
 *     status: N              the expected exit status, 0 by default
 *     stderr: TEXT           standard error must contain TEXT
 *     stderr-line: TEXT      standard error must have a line that is
 *                            exactly TEXT, leading spaces included
 *                            (only the one space after the colon is
 *                            dropped); up to MAX_STDERR stderr and
 *                            stderr-line settings in all
 *     stdout-contains: TEXT  standard output must contain TEXT
 *     stdout:                the rest of the file is the exact output;
 *                            without it and stdout-contains, there must
 *                            be no output
 *
 * CR LF counts as LF in the case file and in the output, as in
 * runexample.c. The driver exits with 0 if the case passes, 77 if it
 * is skipped, which Meson and CTest report as a skip, and 1 if not.
 * The driver is C rather than a script so that Meson and CMake can run
 * it on every platform without another dependency.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

/* popen(), pclose(), chdir() and setenv() are POSIX, not C99 */
#ifndef _WIN32
  #define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <direct.h>
  #define popen _popen
  #define pclose _pclose
  #define chdir _chdir
  /* Binary mode keeps the CR LF line ends, which are compared as LF */
  #define POPEN_READ "rb"
#else
  #include <sys/wait.h>
  #include <unistd.h>
  #define POPEN_READ "r"
#endif

#define MAX_STDERR 4
#define MAX_ENV 4

/* The exit status of a skipped case */
#define SKIPPED 77

/* A text with its lines, CR LF read as LF */
typedef struct {
    char *data;
    size_t length;
    char **lines;
    size_t lineCount;
} Text;

/* What a case file says; the strings point into its text */
typedef struct {
    char *args;
    const char *expr;
    char *files;
    const char *input;
    char *env[MAX_ENV];
    int envCount;
    const char *stderrTexts[MAX_STDERR];
    int stderrWholeLine[MAX_STDERR];
    int stderrCount;
    const char *stdoutContains;
    int status;
    char *expected;     /* the exact output, NULL if not given */
} Case;

/*
 * Read a whole stream, dropping each CR that comes before an LF.
 * Returns 0, or -1 if memory allocation failed.
 */
static int
readStream(FILE *stream, Text *text) {
    size_t size = 4096;
    size_t length = 0;
    char *data;
    int c;

    memset(text, 0, sizeof(*text));
    data = malloc(size);
    if (data == NULL)
        return(-1);
    while ((c = getc(stream)) != EOF) {
        if (length + 2 > size) {
            char *bigger = realloc(data, size * 2);

            if (bigger == NULL) {
                free(data);
                return(-1);
            }
            data = bigger;
            size *= 2;
        }
        if ((c == '\n') && (length > 0) && (data[length - 1] == '\r'))
            length--;
        data[length++] = (char) c;
    }
    data[length] = 0;
    text->data = data;
    text->length = length;
    return(0);
}

/*
 * Split a text into lines, in place: each LF becomes a NUL. A last
 * line without LF counts as a line too. Returns 0, or -1 if memory
 * allocation failed.
 */
static int
splitLines(Text *text) {
    size_t count = 0;
    size_t i;
    char *start;

    for (i = 0; i < text->length; i++) {
        if (text->data[i] == '\n')
            count++;
    }
    if ((text->length > 0) && (text->data[text->length - 1] != '\n'))
        count++;

    text->lines = malloc((count + 1) * sizeof(char *));
    if (text->lines == NULL)
        return(-1);
    start = text->data;
    for (i = 0; i < text->length; i++) {
        if (text->data[i] == '\n') {
            text->data[i] = 0;
            text->lines[text->lineCount++] = start;
            start = text->data + i + 1;
        }
    }
    if (text->lineCount < count)
        text->lines[text->lineCount++] = start;
    return(0);
}

static void
freeText(Text *text) {
    free(text->lines);
    free(text->data);
}

/*
 * Read a file, and split it into lines if lines is set. Returns 0, or
 * -1 after reporting the problem.
 */
static int
readFile(const char *path, Text *text, int lines) {
    FILE *file = fopen(path, "rb");
    int ret;

    if (file == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return(-1);
    }
    ret = readStream(file, text);
    fclose(file);
    if ((ret == 0) && lines)
        ret = splitLines(text);
    if (ret < 0) {
        fprintf(stderr, "out of memory reading %s\n", path);
        freeText(text);
        return(-1);
    }
    return(0);
}

/*
 * If line is "key: value" or "key:", return the value, else NULL.
 */
static char *
valueOf(char *line, const char *key) {
    size_t length = strlen(key);

    if ((strncmp(line, key, length) != 0) || (line[length] != ':'))
        return(NULL);
    line += length + 1;
    if (*line == ' ')
        line++;
    return(line);
}

/*
 * Join the lines from first on, each followed by LF. Returns the text,
 * to be freed with free(), or NULL if memory allocation failed.
 */
static char *
joinLines(const Text *text, size_t first) {
    size_t size = 1;
    size_t i;
    char *joined;
    char *end;

    for (i = first; i < text->lineCount; i++)
        size += strlen(text->lines[i]) + 1;
    joined = malloc(size);
    if (joined == NULL)
        return(NULL);
    end = joined;
    for (i = first; i < text->lineCount; i++) {
        size_t length = strlen(text->lines[i]);

        memcpy(end, text->lines[i], length);
        end += length;
        *end++ = '\n';
    }
    *end = 0;
    return(joined);
}

/*
 * Read the settings of a case. Returns 0, or -1 after reporting the
 * problem.
 */
static int
parseCase(const char *path, Text *text, Case *test) {
    size_t i;
    char *value;

    memset(test, 0, sizeof(*test));
    if (readFile(path, text, 1) < 0)
        return(-1);
    for (i = 0; i < text->lineCount; i++) {
        char *line = text->lines[i];

        if ((line[0] == '#') || (line[0] == 0))
            continue;
        if ((value = valueOf(line, "args")) != NULL) {
            test->args = value;
        } else if ((value = valueOf(line, "expr")) != NULL) {
            test->expr = value;
        } else if ((value = valueOf(line, "files")) != NULL) {
            test->files = value;
        } else if ((value = valueOf(line, "stdin")) != NULL) {
            test->input = value;
        } else if ((value = valueOf(line, "env")) != NULL) {
            if (test->envCount == MAX_ENV) {
                fprintf(stderr, "%s:%lu: too many env lines\n", path,
                        (unsigned long) i + 1);
                freeText(text);
                return(-1);
            }
            test->env[test->envCount++] = value;
        } else if ((value = valueOf(line, "status")) != NULL) {
            test->status = atoi(value);
        } else if (((value = valueOf(line, "stderr")) != NULL) ||
                   ((value = valueOf(line, "stderr-line")) != NULL)) {
            if (test->stderrCount == MAX_STDERR) {
                fprintf(stderr, "%s:%lu: too many stderr lines\n", path,
                        (unsigned long) i + 1);
                freeText(text);
                return(-1);
            }
            test->stderrWholeLine[test->stderrCount] =
                (valueOf(line, "stderr-line") != NULL);
            test->stderrTexts[test->stderrCount++] = value;
        } else if ((value = valueOf(line, "stdout-contains")) != NULL) {
            test->stdoutContains = value;
        } else if (valueOf(line, "stdout") != NULL) {
            test->expected = joinLines(text, i + 1);
            if (test->expected == NULL) {
                fprintf(stderr, "out of memory reading %s\n", path);
                freeText(text);
                return(-1);
            }
            break;
        } else {
            fprintf(stderr, "%s:%lu: unknown setting\n", path,
                    (unsigned long) i + 1);
            freeText(text);
            return(-1);
        }
    }
    return(0);
}

#ifndef _WIN32
/* The value of a hexadecimal digit, or -1 */
static int
hexDigit(char c) {
    if ((c >= '0') && (c <= '9'))
        return(c - '0');
    if ((c >= 'a') && (c <= 'f'))
        return(c - 'a' + 10);
    if ((c >= 'A') && (c <= 'F'))
        return(c - 'A' + 10);
    return(-1);
}

/* Replace each \xHH of a value by the byte HH, in place */
static void
unescapeBytes(char *value) {
    char *out = value;

    while (*value != 0) {
        int high = -1;
        int low = -1;

        if ((value[0] == '\\') && (value[1] == 'x'))
            high = hexDigit(value[2]);
        if (high >= 0)
            low = hexDigit(value[3]);
        /* \x00 would end the value, so it stays as written */
        if ((low >= 0) && (high * 16 + low != 0)) {
            *out++ = (char) (high * 16 + low);
            value += 4;
        } else {
            *out++ = *value++;
        }
    }
    *out = 0;
}
#endif

/*
 * Set the variables of the case's env settings in the driver's
 * environment, which the program inherits. Returns 0, SKIPPED on
 * Windows if there are any, or 1 after reporting the problem.
 */
static int
setEnvironment(Case *test) {
#ifdef _WIN32
    if (test->envCount == 0)
        return(0);
    fprintf(stderr, "skipped: env settings need a POSIX environment\n");
    return(SKIPPED);
#else
    int i;

    for (i = 0; i < test->envCount; i++) {
        char *name = test->env[i];
        char *value = strchr(name, '=');

        if ((value == NULL) || (value == name)) {
            fprintf(stderr, "env setting without NAME=: %s\n", name);
            return(1);
        }
        *value++ = 0;
        unescapeBytes(value);
        if (setenv(name, value, 1) != 0) {
            fprintf(stderr, "cannot set %s\n", name);
            return(1);
        }
    }
    return(0);
#endif
}

/*
 * Append an argument to a command line for popen(), quoted for the
 * shell that runs it: /bin/sh on POSIX systems, cmd.exe on Windows,
 * where a path can't contain a double quote. Returns the new end.
 */
static char *
appendQuoted(char *end, const char *arg, size_t length) {
#ifdef _WIN32
    *end++ = '"';
    memcpy(end, arg, length);
    end += length;
    *end++ = '"';
#else
    size_t i;

    *end++ = '\'';
    for (i = 0; i < length; i++) {
        if (arg[i] == '\'') {
            memcpy(end, "'\\''", 4);
            end += 4;
        } else {
            *end++ = arg[i];
        }
    }
    *end++ = '\'';
#endif
    *end++ = ' ';
    return(end);
}

/*
 * Append each word of a list separated by spaces, quoted. Returns the
 * new end.
 */
static char *
appendWords(char *end, const char *words) {
    while (words != NULL) {
        size_t length;

        while (*words == ' ')
            words++;
        if (*words == 0)
            break;
        length = strcspn(words, " ");
        end = appendQuoted(end, words, length);
        words += length;
    }
    return(end);
}

static size_t
lengthOf(const char *text) {
    if (text == NULL)
        return(0);
    return(strlen(text));
}

/*
 * Build the command line. Returns it, to be freed with free(), or NULL
 * if memory allocation failed.
 */
static char *
buildCommand(const char *program, const Case *test, const char *exprPath,
             const char *errPath) {
    size_t size;
    char *command;
    char *end;

    size = 4 * (lengthOf(program) + lengthOf(test->args) +
                lengthOf(exprPath) + lengthOf(test->files) +
                lengthOf(test->input) + lengthOf(errPath)) + 64;
    command = malloc(size);
    if (command == NULL)
        return(NULL);
    end = command;
#ifdef _WIN32
    /* cmd.exe /c removes the outermost quotes, so add a pair */
    *end++ = '"';
#endif
    end = appendQuoted(end, program, strlen(program));
    end = appendWords(end, test->args);
    if (test->expr != NULL) {
        memcpy(end, "-f ", 3);
        end += 3;
        end = appendQuoted(end, exprPath, strlen(exprPath));
    }
    end = appendWords(end, test->files);
    if (test->input != NULL) {
        memcpy(end, "< ", 2);
        end += 2;
        end = appendQuoted(end, test->input, strlen(test->input));
    }
    memcpy(end, "2> ", 3);
    end += 3;
    end = appendQuoted(end, errPath, strlen(errPath));
#ifdef _WIN32
    *end++ = '"';
#endif
    *end = 0;
    return(command);
}

/*
 * Run the command in the data directory and read its standard output.
 * Returns its exit status, or -1 if it couldn't be run.
 */
static int
runCommand(const char *command, const char *dataDir, Text *output) {
    FILE *child;
    int status;

    if (chdir(dataDir) != 0) {
        fprintf(stderr, "cannot change to %s\n", dataDir);
        return(-1);
    }
    fflush(NULL);
    child = popen(command, POPEN_READ);
    if (child == NULL) {
        fprintf(stderr, "cannot run %s\n", command);
        return(-1);
    }
    if (readStream(child, output) < 0) {
        fprintf(stderr, "out of memory reading the output\n");
        pclose(child);
        return(-1);
    }
    status = pclose(child);
#ifndef _WIN32
    if ((status != -1) && WIFEXITED(status))
        status = WEXITSTATUS(status);
    else
        status = -1;
#endif
    return(status);
}

/*
 * WORK-DIRECTORY/NAME.EXTENSION, where NAME is the case file's name
 * without its extension. Returns the path, to be freed with free(), or
 * NULL if memory allocation failed.
 */
static char *
workPath(const char *workDir, const char *casePath, const char *extension) {
    const char *name = casePath;
    const char *cur;
    size_t nameLength;
    size_t dirLength = strlen(workDir);
    char *path;

    for (cur = casePath; *cur != 0; cur++) {
        if ((*cur == '/') || (*cur == '\\'))
            name = cur + 1;
    }
    cur = strrchr(name, '.');
    if (cur == NULL)
        nameLength = strlen(name);
    else
        nameLength = (size_t) (cur - name);

    path = malloc(dirLength + nameLength + strlen(extension) + 2);
    if (path == NULL)
        return(NULL);
    memcpy(path, workDir, dirLength);
    path[dirLength] = '/';
    memcpy(path + dirLength + 1, name, nameLength);
    strcpy(path + dirLength + 1 + nameLength, extension);
    return(path);
}

static int
writeFile(const char *path, const char *content) {
    FILE *file = fopen(path, "wb");
    int ret = 0;

    if (file == NULL) {
        fprintf(stderr, "cannot create %s\n", path);
        return(-1);
    }
    if (fputs(content, file) < 0)
        ret = -1;
    if (fclose(file) != 0)
        ret = -1;
    if (ret < 0)
        fprintf(stderr, "cannot write %s\n", path);
    return(ret);
}

/*
 * Whether text has a line, ended by LF or by the end of the text, that
 * is exactly line.
 */
static int
hasLine(const char *text, const char *line) {
    size_t length = strlen(line);

    while (text != NULL) {
        if ((strncmp(text, line, length) == 0) &&
            ((text[length] == '\n') || (text[length] == 0)))
            return(1);
        text = strchr(text, '\n');
        if (text != NULL)
            text++;
    }
    return(0);
}

/*
 * Compare what the program did with what the case expects, and explain
 * each difference on stderr. Returns 0 if they agree, 1 if not.
 */
static int
compare(const Case *test, int status, const Text *output,
        const Text *errors) {
    int ret = 0;
    int i;

    if (status != test->status) {
        fprintf(stderr, "exit status %d, expected %d\n", status,
                test->status);
        ret = 1;
    }
    for (i = 0; i < test->stderrCount; i++) {
        if (test->stderrWholeLine[i]) {
            if (!hasLine(errors->data, test->stderrTexts[i])) {
                fprintf(stderr, "standard error lacks the line \"%s\"\n",
                        test->stderrTexts[i]);
                ret = 1;
            }
        } else if (strstr(errors->data, test->stderrTexts[i]) == NULL) {
            fprintf(stderr, "standard error lacks \"%s\"\n",
                    test->stderrTexts[i]);
            ret = 1;
        }
    }
    if ((test->stdoutContains != NULL) &&
        (strstr(output->data, test->stdoutContains) == NULL)) {
        fprintf(stderr, "standard output lacks \"%s\"\n",
                test->stdoutContains);
        ret = 1;
    }
    if ((test->expected != NULL) &&
        (strcmp(output->data, test->expected) != 0)) {
        fprintf(stderr, "--- expected output ---\n%s", test->expected);
        ret = 1;
    }
    if ((test->expected == NULL) && (test->stdoutContains == NULL) &&
        (output->length != 0)) {
        fprintf(stderr, "expected no output\n");
        ret = 1;
    }
    if (ret != 0) {
        fprintf(stderr, "--- standard output ---\n%s", output->data);
        fprintf(stderr, "--- standard error ---\n%s", errors->data);
    }
    return(ret);
}

int
main(int argc, char **argv) {
    Text caseText;
    Text output;
    Text errors;
    Case test;
    char *exprPath = NULL;
    char *errPath = NULL;
    char *command = NULL;
    int status;
    int ret = 1;

    if (argc != 5) {
        fprintf(stderr, "usage: %s PROGRAM CASE-FILE DATA-DIRECTORY "
                "WORK-DIRECTORY\n", argv[0]);
        return(2);
    }
    memset(&output, 0, sizeof(output));
    memset(&errors, 0, sizeof(errors));
    if (parseCase(argv[2], &caseText, &test) < 0) {
        free(test.expected);
        return(1);
    }

    ret = setEnvironment(&test);
    if (ret != 0)
        goto done;
    ret = 1;
    exprPath = workPath(argv[4], argv[2], ".xpath");
    errPath = workPath(argv[4], argv[2], ".stderr");
    if ((exprPath == NULL) || (errPath == NULL)) {
        fprintf(stderr, "out of memory\n");
        goto done;
    }
    if ((test.expr != NULL) && (writeFile(exprPath, test.expr) < 0))
        goto done;
    command = buildCommand(argv[1], &test, exprPath, errPath);
    if (command == NULL) {
        fprintf(stderr, "out of memory\n");
        goto done;
    }

    status = runCommand(command, argv[3], &output);
    if (status < 0)
        goto done;
    if (readFile(errPath, &errors, 0) < 0)
        goto done;
    ret = compare(&test, status, &output, &errors);
    if (ret != 0)
        fprintf(stderr, "--- command ---\n%s\n", command);

done:
    if (exprPath != NULL)
        remove(exprPath);
    if (errPath != NULL)
        remove(errPath);
    free(command);
    free(errPath);
    free(exprPath);
    free(errors.data);
    free(output.data);
    free(test.expected);
    freeText(&caseText);
    return(ret);
}
