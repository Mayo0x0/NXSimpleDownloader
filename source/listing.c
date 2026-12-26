#include "listing.h"
#include <ctype.h>
#include <string.h>

/* Case-insensitive strstr; strcasestr is not portable */
static const char *find_ci(const char *s, const char *needle) {
    size_t n = strlen(needle);
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && tolower((unsigned char)s[i]) == needle[i]) i++;
        if (i == n) return s;
    }
    return NULL;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

void url_decode(const char *in, char *out, size_t max) {
    size_t o = 0;
    while (*in && o + 1 < max) {
        int hi, lo;
        if (in[0] == '%' && (hi = hexval(in[1])) >= 0 && (lo = hexval(in[2])) >= 0) {
            out[o++] = (char)(hi * 16 + lo);
            in += 3;
        } else {
            out[o++] = *in++;
        }
    }
    out[o] = '\0';
}

const char *url_path(const char *url) {
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    p = strchr(p, '/');
    return p ? p : "/";
}

/* Turns one raw href into a direct-child name, or returns false to skip it */
static bool to_child(char *href, const char *dir_path) {
    /* nginx & co. escape '&' in attributes */
    char *amp;
    while ((amp = strstr(href, "&amp;")) != NULL)
        memmove(amp + 1, amp + 5, strlen(amp + 5) + 1);

    /* IIS links with absolute paths: keep only those below the listed dir */
    size_t dl = strlen(dir_path);
    if (href[0] == '/') {
        if (strncmp(href, dir_path, dl) != 0) return false;
        memmove(href, href + dl, strlen(href + dl) + 1);
    }
    if (strncmp(href, "./", 2) == 0)          /* Caddy */
        memmove(href, href + 2, strlen(href + 2) + 1);

    if (!href[0] || href[0] == '?' || href[0] == '#' || href[0] == '/') return false;
    if (strncmp(href, "..", 2) == 0) return false;            /* parent link */
    if (strchr(href, ':')) return false;                       /* http:, mailto:, javascript: */
    char *slash = strchr(href, '/');
    if (slash && slash[1] != '\0') return false;               /* not a direct child */
    if (strchr(href, '?')) return false;                       /* sort links etc. */
    return true;
}

int listing_parse(const char *html, const char *dir_path, ListItem *out, int max) {
    int n = 0;
    const char *p = html;
    while (n < max && (p = find_ci(p, "href=")) != NULL) {
        p += 5;
        char q = *p;
        if (q != '"' && q != '\'') continue;
        const char *start = ++p;
        const char *end = strchr(start, q);
        if (!end) break;
        p = end + 1;

        size_t len = (size_t)(end - start);
        if (len >= sizeof(out[0].href)) continue;
        char href[sizeof(out[0].href)];
        memcpy(href, start, len);
        href[len] = '\0';
        if (!to_child(href, dir_path)) continue;

        /* Apache fancy index links each name twice (icon + text) */
        bool dup = false;
        for (int i = 0; i < n && !dup; i++) dup = strcmp(out[i].href, href) == 0;
        if (dup) continue;

        ListItem *it = &out[n++];
        strcpy(it->href, href);
        size_t hl = strlen(href);
        it->is_dir = href[hl - 1] == '/';
        if (it->is_dir) href[hl - 1] = '\0';
        url_decode(href, it->name, sizeof(it->name));
    }
    return n;
}
