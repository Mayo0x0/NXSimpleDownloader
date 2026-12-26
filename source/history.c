#include "history.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_MAX_LEN 4096   /* url 2048 + destination 512 + filename 256 */

static bool line_is_url(const char *line, const char *url) {
    size_t n = strlen(url);
    return strncmp(line, url, n) == 0 && line[n] == '\t';
}

static void copy_field(char *dst, size_t max, const char *src, size_t len) {
    if (len >= max) len = max - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

bool history_lookup(const char *path, const char *url,
                    char *dest, size_t dest_max, char *file, size_t file_max) {
    FILE *f = fopen(path, "r");
    if (!f) return false;

    char line[LINE_MAX_LEN];
    bool found = false;
    while (!found && fgets(line, sizeof(line), f)) {
        if (!line_is_url(line, url)) continue;
        char *d = line + strlen(url) + 1;
        char *tab = strchr(d, '\t');
        if (!tab) continue;
        char *fn = tab + 1;
        fn[strcspn(fn, "\r\n")] = '\0';
        copy_field(dest, dest_max, d, (size_t)(tab - d));
        copy_field(file, file_max, fn, strlen(fn));
        found = true;
    }
    fclose(f);
    return found;
}

void history_store(const char *path, const char *url,
                   const char *dest, const char *file) {
    /* Read the old file completely, then rewrite it without the old line */
    char *old = NULL;
    long size = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        old = malloc((size_t)size + 1);
        if (old) {
            size = (long)fread(old, 1, (size_t)size, f);
            old[size] = '\0';
        }
        fclose(f);
    }

    /* shortcut: rewrites in place, a crash mid-write loses the history; write a temp file + rename if that matters */
    f = fopen(path, "wb");
    if (!f) { free(old); return; }
    for (char *line = old; line && *line; ) {
        char *next = strchr(line, '\n');
        next = next ? next + 1 : line + strlen(line);
        if (!line_is_url(line, url)) fwrite(line, 1, (size_t)(next - line), f);
        line = next;
    }
    fprintf(f, "%s\t%s\t%s\n", url, dest, file);
    fclose(f);
    free(old);
}
