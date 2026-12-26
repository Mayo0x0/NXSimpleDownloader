#pragma once
#include <stdbool.h>
#include <stddef.h>

/* One file or folder from a web server directory listing */
typedef struct {
    char name[256];   /* decoded, for display and as default filename */
    char href[512];   /* still URL-encoded, relative to the listed dir */
    bool is_dir;
} ListItem;

/*
 * Extracts the direct children of a directory from an HTML auto-index page
 * (Apache, nginx, lighttpd, IIS, Caddy, python http.server).
 * dir_path is the URL path of the listed directory, e.g. "/files/".
 * Returns the number of items written to out.
 */
int listing_parse(const char *html, const char *dir_path, ListItem *out, int max);

/* Decodes %XX escapes; out is always NUL-terminated */
void url_decode(const char *in, char *out, size_t max);

/* Returns the path part of an http(s) URL ("/" if there is none) */
const char *url_path(const char *url);
