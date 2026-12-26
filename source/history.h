#pragma once
#include <stdbool.h>
#include <stddef.h>

/*
 * Remembers where a downloaded URL was saved.
 * File format: one "url<TAB>destination<TAB>filename" line per URL.
 */

/* Fills dest and file if url is in the history file; returns false otherwise */
bool history_lookup(const char *path, const char *url,
                    char *dest, size_t dest_max, char *file, size_t file_max);

/* Adds or replaces the line for url */
void history_store(const char *path, const char *url,
                   const char *dest, const char *file);
