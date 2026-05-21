#include "ini.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#define MAX_LINE 1024

static char *lstrip(char *s) {
    while (isspace((unsigned char)*s)) s++;
    return s;
}

static void rstrip(char *s) {
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)*(end - 1))) end--;
    *end = '\0';
}

int ini_parse(const char *filename, ini_handler handler, void *user) {
    FILE *f = fopen(filename, "r");
    if (!f) return -1;

    char line[MAX_LINE];
    char section[128] = "";
    int lineno = 0;
    int error = 0;

    while (fgets(line, sizeof(line), f)) {
        lineno++;
        char *s = lstrip(line);
        rstrip(s);

        if (*s == '\0' || *s == ';' || *s == '#') continue;

        if (*s == '[') {
            char *end = strchr(s + 1, ']');
            if (end) {
                *end = '\0';
                char *sec = lstrip(s + 1);
                rstrip(sec);
                strncpy(section, sec, sizeof(section) - 1);
                section[sizeof(section) - 1] = '\0';
            }
            continue;
        }

        char *eq = strchr(s, '=');
        if (!eq) continue;

        *eq = '\0';
        char *name  = s;
        char *value = lstrip(eq + 1);
        rstrip(name);
        rstrip(value);

        if (!handler(user, section, name, value)) {
            error = lineno;
            break;
        }
    }

    fclose(f);
    return error;
}
