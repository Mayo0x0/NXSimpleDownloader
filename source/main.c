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

typedef struct {
    char url[MAX_URL];
    char destination[MAX_PATH];
    char filename[256];
    bool ssl_verify;   /* true = verify certificate (default) */
} DownloadConfig;

/* ── INI callback ────────────────────────────────────────────────── */
static int on_ini(void *user, const char *section,
                  const char *name, const char *value) {
    DownloadConfig *cfg = (DownloadConfig *)user;
    if (strcmp(section, "downloader") != 0) return 1;

    if      (strcmp(name, "url")         == 0) strncpy(cfg->url,         value, MAX_URL  - 1);
    else if (strcmp(name, "destination") == 0) strncpy(cfg->destination, value, MAX_PATH - 1);
    else if (strcmp(name, "filename")    == 0) strncpy(cfg->filename,    value, 255);
    else if (strcmp(name, "ssl_verify")  == 0)
        cfg->ssl_verify = !(strcmp(value, "false") == 0 ||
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
    /* Reject standalone ".." and any "/../"-style segments */
    if (strcmp(s, "..") == 0) return true;
    if (strstr(s, "/../") != NULL) return true;
    if (strstr(s, "/..") != NULL &&
        s[strlen(s) - 3] == '/' &&
        s[strlen(s) - 2] == '.' &&
        s[strlen(s) - 1] == '.') return true;
    /* Simpler catch-all: any occurrence of "/.." */
    if (strstr(s, "/..") != NULL) return true;
    return false;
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

static void write_example_config(void) {
    mkdir(CONFIG_DIR, 0777);
    FILE *f = fopen(CONFIG_PATH, "w");
    if (!f) return;
    fprintf(f,
        "[downloader]\n"
        "url         = https://example.com/myfile.nro\n"
        "destination = sdmc:/switch/MyApp/\n"
        "filename    = myfile.nro\n"
        "; ssl_verify = false\n");
    fclose(f);
}

static void wait_for_plus(PadState *pad) {
    printf("\nPress [+] to exit.\n");
    consoleUpdate(NULL);
    while (appletMainLoop()) {
        padUpdate(pad);
        if (padGetButtonsDown(pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
        svcSleepThread(16 * 1000000ULL);   /* ~60 Hz, avoid busy loop */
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

    printf("============================\n");
    printf("   NX Simple Downloader\n");
    printf("============================\n\n");

    /* --- Read config --- */
    DownloadConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.ssl_verify = true;   /* secure default */

    printf("Config: %s\n\n", CONFIG_PATH);
    consoleUpdate(NULL);

    int ini_rc = ini_parse(CONFIG_PATH, on_ini, &cfg);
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
    if (!cfg.url[0] || !cfg.destination[0] || !cfg.filename[0]) {
        printf("[ERROR] url, destination and filename must be set.\n");
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }

    ensure_trailing_slash(cfg.destination, MAX_PATH);

    /* ── Security checks ─────────────────────────────────────── */
    if (!is_sdmc_path(cfg.destination)) {
        printf("[ERROR] destination must start with sdmc:/\n");
        printf("        Writing to NAND or other locations is not allowed.\n");
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }
    if (has_traversal(cfg.destination)) {
        printf("[ERROR] destination contains illegal path traversal (..).\n");
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }
    if (!filename_is_safe(cfg.filename)) {
        printf("[ERROR] filename must not contain / \\ or .. sequences.\n");
        wait_for_plus(&pad);
        consoleExit(NULL);
        return 1;
    }

    char out_path[MAX_PATH + 256];
    snprintf(out_path, sizeof(out_path), "%s%s",
             cfg.destination, cfg.filename);

    printf("URL:        %s\n", cfg.url);
    printf("Target:     %s\n", out_path);
    printf("SSL verify: %s\n\n", cfg.ssl_verify ? "on" : "off (self-signed OK)");
    consoleUpdate(NULL);

    /* --- Initialize network --- */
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
    printf(" OK\n\n");
    consoleUpdate(NULL);

    /* --- Create target directory if needed --- */
    mkdir(cfg.destination, 0777);

    /* --- Start download --- */
    int status = http_download(cfg.url, out_path, cfg.ssl_verify);

    socketExit();
    nifmExit();

    if (status != 200) {
        printf("\n[ERROR] Download failed (status %d).\n", status);
    }

    wait_for_plus(&pad);
    consoleExit(NULL);
    return (status == 200) ? 0 : 1;
}
