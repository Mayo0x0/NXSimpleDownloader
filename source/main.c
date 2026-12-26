#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>
#include "ini.h"
#include "http.h"
#include "listing.h"
#include "history.h"

#define CONFIG_PATH  "sdmc:/switch/NXSimpleDownloader/config.ini"
#define CONFIG_DIR   "sdmc:/switch/NXSimpleDownloader"
#define HISTORY_PATH "sdmc:/switch/NXSimpleDownloader/history.txt"
#define MAX_URL      2048
#define MAX_PATH     512
/* shortcut: list has no scrolling, so it is capped to fit one screen; add a scroll window if users need more */
#define MAX_ENTRIES  20
#define MAX_ITEMS    256  /* files/folders shown per listed directory */
#define LIST_ROWS    28   /* visible rows in the file browser */

/* One download entry = one [section] in config.ini; the section name is the label */
typedef struct {
    char name[128];    /* same size as the INI parser's section buffer */
    char url[MAX_URL];
    char destination[MAX_PATH];
    char filename[256];
    bool ssl_verify;   /* true = verify certificate (default) */
    bool browse;       /* url is a directory listing to pick files from */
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
    else if (strcmp(name, "browse")      == 0)
        e->browse = strcmp(value, "true") == 0 ||
                    strcmp(value, "1")    == 0 ||
                    strcmp(value, "yes")  == 0;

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
        "filename    = other.nro\n"
        "\n"
        "; browse = true lists a web server directory (needs directory listing on)\n"
        "[My Server]\n"
        "url         = http://192.168.1.10/files/\n"
        "browse      = true\n"
        "destination = sdmc:/switch/\n");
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
        const char *tag = g_cfg.entries[i].browse ? "  [browse]" : "";
        if (i == sel) printf("\x1b[36m > %s%s\x1b[0m\n", g_cfg.entries[i].name, tag);
        else          printf("   %s%s\n", g_cfg.entries[i].name, tag);
    }

    const Entry *e = &g_cfg.entries[sel];
    printf("\n----------------------------\n");
    printf("URL:        %.66s\n", e->url);
    if (e->browse)
        printf("Mode:       browse directory listing\n");
    else
        printf("Target:     %.50s%.30s\n", e->destination, e->filename);
    printf("SSL verify: %s\n", e->ssl_verify ? "on" : "off (self-signed OK)");
    printf("----------------------------\n\n");
    printf("[Up/Down] Select   [A] Download   [+] Exit\n");
    consoleUpdate(NULL);
}

static bool run_download(PadState *pad, Entry *e) {
    consoleClear();
    print_header();
    printf("Entry: %s\n\n", e->name);

    bool ok = false;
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
        ok = status == 200;
        if (!ok)
            printf("\n[ERROR] Download failed (status %d).\n", status);
    }

    printf("\nPress [B] to return to the list.\n");
    consoleUpdate(NULL);
    wait_for_buttons(pad, HidNpadButton_B);
    return ok;
}

/* ── Directory browser ───────────────────────────────────────────── */
static ListItem g_items[MAX_ITEMS];   /* ~200 KB, too big for the stack */

/* Shows the software keyboard prefilled with buf; false if cancelled or empty */
static bool prompt_text(const char *title, const char *ok_text, char *buf, size_t size) {
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
    swkbdConfigMakePresetDefault(&kbd);
    /* Header is only drawn for short inputs, so the OK button names the step too */
    swkbdConfigSetHeaderText(&kbd, title);
    swkbdConfigSetGuideText(&kbd, title);
    swkbdConfigSetOkButtonText(&kbd, ok_text);
    swkbdConfigSetInitialText(&kbd, buf);
    swkbdConfigSetStringLenMax(&kbd, (u32)(size - 1));

    char out[MAX_PATH];
    Result rc = swkbdShow(&kbd, out, sizeof(out) < size ? sizeof(out) : size);
    swkbdClose(&kbd);
    if (R_FAILED(rc) || !out[0]) return false;
    snprintf(buf, size, "%s", out);
    return true;
}

/* Asks where to save url (prefilled from history) and downloads it */
static void download_listed_file(PadState *pad, const Entry *src,
                                 const char *url, const char *name) {
    Entry e;
    memset(&e, 0, sizeof(e));
    snprintf(e.name, sizeof(e.name), "%s", name);
    snprintf(e.url, sizeof(e.url), "%s", url);
    e.ssl_verify = src->ssl_verify;

    if (!history_lookup(HISTORY_PATH, url, e.destination, sizeof(e.destination),
                        e.filename, sizeof(e.filename))) {
        snprintf(e.destination, sizeof(e.destination), "%s",
                 src->destination[0] ? src->destination : "sdmc:/");
        snprintf(e.filename, sizeof(e.filename), "%s", name);
    }

    if (!prompt_text("Save to directory", "Next", e.destination, sizeof(e.destination))) return;
    if (!prompt_text("Save as file name", "Download", e.filename, sizeof(e.filename))) return;

    /* run_download normalises destination, so the history stores the final path */
    if (run_download(pad, &e))
        history_store(HISTORY_PATH, url, e.destination, e.filename);
}

/* Fetches and parses dir_url into g_items; returns the item count or -1 */
static int load_listing(const char *dir_url, bool ssl_verify) {
    consoleClear();
    print_header();
    printf("Loading %.66s\n\n", dir_url);
    consoleUpdate(NULL);

    char *html = NULL;
    size_t len = 0;
    FILE *mem = open_memstream(&html, &len);
    if (!mem) return -1;
    /* shortcut: the whole listing page is held in RAM, fine for normal auto-index pages */
    int status = http_download_to(dir_url, mem, ssl_verify);
    fclose(mem);   /* NUL-terminates html */

    int n = status == 200 ? listing_parse(html, url_path(dir_url), g_items, MAX_ITEMS) : -1;
    free(html);
    return n;
}

static void draw_browser(const Entry *e, const char *dir_url, int count, int sel) {
    consoleClear();
    print_header();
    printf("%s\n%.78s\n\n", e->name, dir_url);

    if (count == 0) printf("   (empty directory)\n");
    int first = sel - LIST_ROWS / 2;
    if (first > count - LIST_ROWS) first = count - LIST_ROWS;
    if (first < 0) first = 0;
    for (int i = first; i < count && i < first + LIST_ROWS; i++) {
        const ListItem *it = &g_items[i];
        if (i == sel) printf("\x1b[36m > %.70s%s\x1b[0m\n", it->name, it->is_dir ? "/" : "");
        else          printf("   %.70s%s\n", it->name, it->is_dir ? "/" : "");
    }
    if (count > LIST_ROWS) printf("\n   %d / %d\n", sel + 1, count);

    printf("\n[Up/Down] Select   [A] Open / Download   [B] Back\n");
    consoleUpdate(NULL);
}

/* File browser for a browse entry; returns when the user leaves its root with B */
static void browse_entry(PadState *pad, Entry *e) {
    char root[MAX_URL], dir[MAX_URL];
    snprintf(root, sizeof(root), "%s", e->url);
    ensure_trailing_slash(root, sizeof(root));   /* listing URLs must end with / */
    snprintf(dir, sizeof(dir), "%s", root);

    int count = load_listing(dir, e->ssl_verify);
    int sel = 0;
    for (;;) {
        if (count < 0) {
            printf("\n[ERROR] Could not load the directory listing.\n");
            printf("Is directory listing enabled on the server?\n");
            printf("\nPress [B] to go back.\n");
            consoleUpdate(NULL);
            wait_for_buttons(pad, HidNpadButton_B);
            count = 0;
        }
        draw_browser(e, dir, count, sel);

        u64 down = wait_for_buttons(pad, HidNpadButton_AnyUp | HidNpadButton_AnyDown |
                                         HidNpadButton_A | HidNpadButton_B);
        if (!down) return;   /* applet is closing */

        if (down & HidNpadButton_B) {
            if (strcmp(dir, root) == 0) return;
            /* Go up one level: drop the last "name/" */
            size_t l = strlen(dir) - 1;
            while (l > 0 && dir[l - 1] != '/') l--;
            dir[l] = '\0';
            count = load_listing(dir, e->ssl_verify);
            sel = 0;
        } else if (count > 0 && (down & HidNpadButton_AnyUp)) {
            sel = (sel + count - 1) % count;
        } else if (count > 0 && (down & HidNpadButton_AnyDown)) {
            sel = (sel + 1) % count;
        } else if (count > 0 && (down & HidNpadButton_A)) {
            const ListItem *it = &g_items[sel];
            char url[MAX_URL];
            if (snprintf(url, sizeof(url), "%s%s", dir, it->href) >= (int)sizeof(url))
                continue;   /* too long to request */
            if (it->is_dir) {
                snprintf(dir, sizeof(dir), "%s", url);
                count = load_listing(dir, e->ssl_verify);
                sel = 0;
            } else {
                download_listed_file(pad, e, url, it->name);
            }
        }
    }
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
            Entry *e = &g_cfg.entries[sel];
            if (e->browse) browse_entry(&pad, e);
            else           run_download(&pad, e);
            draw_menu(sel);
        }
        svcSleepThread(16 * 1000000ULL);   /* ~60 Hz, avoid busy loop */
    }

    socketExit();
    nifmExit();
    consoleExit(NULL);
    return 0;
}
