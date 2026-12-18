#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>
#include "ini.h"
#include "http.h"

#define CONFIG_PATH  "sdmc:/switch/NXSimpleDownloader/config.ini"
#define CONFIG_DIR   "sdmc:/switch/NXSimpleDownloader"
#define MAX_URL      2048
#define MAX_PATH     512
/* shortcut: list has no scrolling, so it is capped to fit one screen; add a scroll window if users need more */
#define MAX_ENTRIES  20

/* One download entry = one [section] in config.ini; the section name is the label */
typedef struct {
    char name[128];    /* same size as the INI parser's section buffer */
    char url[MAX_URL];
    char destination[MAX_PATH];
    char filename[256];
    bool ssl_verify;   /* true = verify certificate (default) */
} Entry;

typedef struct {
    Entry entries[MAX_ENTRIES];
    int   count;
    bool  overflow;    /* more sections than MAX_ENTRIES */
} Config;

static Config g_cfg;   /* ~58 KB, too big for the stack */

/* ── INI callback ────────────────────────────────────────────────── */
static int on_ini(void *user, const char *section,
                  const char *name, const char *value) {
    Config *cfg = (Config *)user;
    if (!section[0]) return 1;   /* keys before the first [section] are ignored */

    /* A new section name starts a new entry */
    if (cfg->count == 0 || strcmp(cfg->entries[cfg->count - 1].name, section) != 0) {
        if (cfg->count == MAX_ENTRIES) { cfg->overflow = true; return 1; }
        Entry *n = &cfg->entries[cfg->count++];
        memset(n, 0, sizeof(*n));
        strncpy(n->name, section, sizeof(n->name) - 1);
        n->ssl_verify = true;    /* secure default */
    }
    Entry *e = &cfg->entries[cfg->count - 1];

    if      (strcmp(name, "url")         == 0) strncpy(e->url,         value, MAX_URL  - 1);
    else if (strcmp(name, "destination") == 0) strncpy(e->destination, value, MAX_PATH - 1);
    else if (strcmp(name, "filename")    == 0) strncpy(e->filename,    value, 255);
    else if (strcmp(name, "ssl_verify")  == 0)
        e->ssl_verify = !(strcmp(value, "false") == 0 ||
                          strcmp(value, "0")     == 0 ||
                          strcmp(value, "no")    == 0);

    return 1;
}

/* ── Helpers ─────────────────────────────────────────────────────── */
static void ensure_trailing_slash(char *path, size_t max) {
    size_t len = strlen(path);
    if (len > 0 && path[len - 1] != '/' && len + 1 < max) {
        path[len] = '/'; path[len + 1] = '\0';
    }
}

/*
 * Security: destination must be on the SD card.
 * Rejects any path that does not start with "sdmc:/".
 */
static bool is_sdmc_path(const char *path) {
    return strncmp(path, "sdmc:/", 6) == 0;
}

/*
 * Security: reject path traversal sequences ("..").
 * Checks both "destination" and "filename" to prevent escaping the SD card.
 */
static bool has_traversal(const char *s) {
    return strcmp(s, "..") == 0 || strstr(s, "/..") != NULL;
}

/*
 * Security: filename must not contain directory separators.
 * Prevents writing to arbitrary subdirectories via the filename field.
 */
static bool filename_is_safe(const char *name) {
    return strchr(name, '/') == NULL &&
           strchr(name, '\\') == NULL &&
           strcmp(name, "..") != 0 &&
           strcmp(name, ".") != 0;
}

/* Returns NULL if the entry may be downloaded, otherwise the reason */
static const char *validate_entry(Entry *e) {
    if (!e->url[0] || !e->destination[0] || !e->filename[0])
        return "url, destination and filename must be set.";
    ensure_trailing_slash(e->destination, MAX_PATH);
    if (!is_sdmc_path(e->destination))
        return "destination must start with sdmc:/ (NAND is not allowed).";
    if (has_traversal(e->destination))
        return "destination contains illegal path traversal (..).";
    if (!filename_is_safe(e->filename))
        return "filename must not contain / \\ or .. sequences.";
    return NULL;
}

static void write_example_config(void) {
    mkdir(CONFIG_DIR, 0777);
    FILE *f = fopen(CONFIG_PATH, "w");
    if (!f) return;
    fprintf(f,
        "; Each [section] is one download entry; its name is shown in the list.\n"
        "\n"
        "[My App]\n"
        "url         = https://example.com/myfile.nro\n"
        "destination = sdmc:/switch/MyApp/\n"
        "filename    = myfile.nro\n"
        "; ssl_verify = false\n"
        "\n"
        "[Other App]\n"
        "url         = https://example.com/other.nro\n"
        "destination = sdmc:/switch/OtherApp/\n"
        "filename    = other.nro\n");
    fclose(f);
}

/* Blocks until one of the given buttons is pressed; returns the pressed buttons */
static u64 wait_for_buttons(PadState *pad, u64 mask) {
    while (appletMainLoop()) {
        padUpdate(pad);
        u64 down = padGetButtonsDown(pad) & mask;
        if (down) return down;
        consoleUpdate(NULL);
        svcSleepThread(16 * 1000000ULL);   /* ~60 Hz, avoid busy loop */
    }
    return 0;
}

static void wait_for_plus(PadState *pad) {
    printf("\nPress [+] to exit.\n");
    consoleUpdate(NULL);
    wait_for_buttons(pad, HidNpadButton_Plus);
}

static void print_header(void) {
    printf("============================\n");
    printf("   NX Simple Downloader\n");
    printf("============================\n\n");
}

/* ── Screens ─────────────────────────────────────────────────────── */
static void draw_menu(int sel) {
    consoleClear();
    print_header();
    if (g_cfg.overflow)
        printf("[WARN] Only the first %d entries are shown.\n\n", MAX_ENTRIES);

    for (int i = 0; i < g_cfg.count; i++) {
        if (i == sel) printf("\x1b[36m > %s\x1b[0m\n", g_cfg.entries[i].name);
        else          printf("   %s\n", g_cfg.entries[i].name);
    }

    const Entry *e = &g_cfg.entries[sel];
    printf("\n----------------------------\n");
    printf("URL:        %.66s\n", e->url);
    printf("Target:     %.50s%.30s\n", e->destination, e->filename);
    printf("SSL verify: %s\n", e->ssl_verify ? "on" : "off (self-signed OK)");
    printf("----------------------------\n\n");
    printf("[Up/Down] Select   [A] Download   [+] Exit\n");
    consoleUpdate(NULL);
}

static void run_download(PadState *pad, Entry *e) {
    consoleClear();
    print_header();
    printf("Entry: %s\n\n", e->name);

    const char *err = validate_entry(e);
    if (err) {
        printf("[ERROR] %s\n", err);
    } else {
        char out_path[MAX_PATH + 256];
        snprintf(out_path, sizeof(out_path), "%s%s", e->destination, e->filename);
        printf("URL:        %s\n", e->url);
        printf("Target:     %s\n\n", out_path);
        consoleUpdate(NULL);

        mkdir(e->destination, 0777);
        int status = http_download(e->url, out_path, e->ssl_verify);
        if (status != 200)
            printf("\n[ERROR] Download failed (status %d).\n", status);
    }

    printf("\nPress [B] to return to the list.\n");
    consoleUpdate(NULL);
    wait_for_buttons(pad, HidNpadButton_B);
}

/* ── main ────────────────────────────────────────────────────────── */
int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    consoleInit(NULL);

    /* Without this, padUpdate() reports no buttons at all */
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    print_header();

    /* --- Read config --- */
    printf("Config: %s\n\n", CONFIG_PATH);
    consoleUpdate(NULL);

    int ini_rc = ini_parse(CONFIG_PATH, on_ini, &g_cfg);
    if (ini_rc < 0) {
        printf("[ERROR] config.ini not found!\n\n");
        printf("An example file has been created:\n  %s\n", CONFIG_PATH);
        write_example_config();
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }
    if (ini_rc > 0) {
        printf("[ERROR] Syntax error in config.ini at line %d.\n", ini_rc);
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }
    if (g_cfg.count == 0) {
        printf("[ERROR] config.ini contains no [section] entries.\n");
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }

    /* --- Initialize network (once for all downloads) --- */
    printf("Network ...");
    consoleUpdate(NULL);

    Result rc = nifmInitialize(NifmServiceType_User);
    if (R_FAILED(rc)) {
        printf(" FAILED (nifm 0x%08X)\n", rc);
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }

    rc = socketInitializeDefault();
    if (R_FAILED(rc)) {
        nifmExit();
        printf(" FAILED (socket 0x%08X)\n", rc);
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }

    /* --- Menu loop --- */
    int sel = 0;
    draw_menu(sel);
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);

        if (down & HidNpadButton_Plus) break;
        if (down & HidNpadButton_AnyUp) {
            sel = (sel + g_cfg.count - 1) % g_cfg.count;
            draw_menu(sel);
        } else if (down & HidNpadButton_AnyDown) {
            sel = (sel + 1) % g_cfg.count;
            draw_menu(sel);
        } else if (down & HidNpadButton_A) {
            run_download(&pad, &g_cfg.entries[sel]);
            draw_menu(sel);
        }
        svcSleepThread(16 * 1000000ULL);   /* ~60 Hz, avoid busy loop */
    }

    socketExit();
    nifmExit();
    consoleExit(NULL);
    return 0;
}
