#pragma once

typedef int (*ini_handler)(void *user, const char *section,
                           const char *name, const char *value);

/* Parse an INI file. Returns 0 on success, -1 on file error,
   or the line number of the first parse error. */
int ini_parse(const char *filename, ini_handler handler, void *user);
