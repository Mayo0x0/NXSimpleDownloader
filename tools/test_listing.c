/*
 * Host-side self-check for the directory listing parser and the history file.
 * Build and run on a PC (not the Switch):
 *   clang tools/test_listing.c -o test_listing && ./test_listing
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../source/listing.c"
#include "../source/history.c"

static ListItem items[64];

static void test_apache(void) {
    const char *html =
        "<tr><td><a href=\"?C=N;O=D\">Name</a></td></tr>"
        "<tr><td><a href=\"/files/\">Parent Directory</a></td></tr>"
        "<tr><td><a href=\"sub/\"><img src=\"/icons/folder.gif\"></a></td>"
        "<td><a href=\"sub/\">sub/</a></td></tr>"
        "<tr><td><a href=\"My%20App.nro\">My App.nro</a></td></tr>"
        "<tr><td><a href='a&amp;b.txt'>a&amp;b.txt</a></td></tr>"
        "<a href=\"https://httpd.apache.org/\">Apache</a>";
    int n = listing_parse(html, "/files/sub2/", items, 64);
    assert(n == 3);
    assert(strcmp(items[0].href, "sub/") == 0 && items[0].is_dir);
    assert(strcmp(items[0].name, "sub") == 0);
    assert(strcmp(items[1].href, "My%20App.nro") == 0 && !items[1].is_dir);
    assert(strcmp(items[1].name, "My App.nro") == 0);
    assert(strcmp(items[2].href, "a&b.txt") == 0);
}

static void test_nginx_iis_caddy(void) {
    int n = listing_parse("<a href=\"../\">../</a><a HREF=\"x.zip\">x.zip</a>",
                          "/d/", items, 64);
    assert(n == 1 && strcmp(items[0].href, "x.zip") == 0);

    /* IIS: absolute links, parent link points one level up */
    n = listing_parse("<A HREF=\"/\">[To Parent Directory]</A>"
                      "<A HREF=\"/files/game.nsp\">game.nsp</A>"
                      "<A HREF=\"/files/Tools/\">Tools</A>"
                      "<A HREF=\"/other/x\">x</A>",
                      "/files/", items, 64);
    assert(n == 2);
    assert(strcmp(items[0].href, "game.nsp") == 0);
    assert(strcmp(items[1].href, "Tools/") == 0 && items[1].is_dir);

    /* Caddy: "./" prefix */
    n = listing_parse("<a href=\"./readme.txt\">readme.txt</a>"
                      "<a href=\"./deep/x/\">no</a>", "/", items, 64);
    assert(n == 1 && strcmp(items[0].href, "readme.txt") == 0);

    /* max is respected */
    n = listing_parse("<a href=\"a\"></a><a href=\"b\"></a><a href=\"c\"></a>", "/", items, 2);
    assert(n == 2);
}

static void test_url_helpers(void) {
    char out[16];
    url_decode("a%2Fb%zz%4", out, sizeof(out));
    assert(strcmp(out, "a/b%zz%4") == 0);
    url_decode("abcdefghijklmnopqrstuvwxyz", out, sizeof(out));
    assert(strlen(out) == 15);
    assert(strcmp(url_path("http://h:8080/a/b/"), "/a/b/") == 0);
    assert(strcmp(url_path("https://host"), "/") == 0);
}

static void test_history(void) {
    const char *path = "test_history.txt";
    char d[64], f[64];
    remove(path);
    assert(!history_lookup(path, "http://h/a", d, sizeof d, f, sizeof f));

    history_store(path, "http://h/a", "sdmc:/one/", "a.nro");
    history_store(path, "http://h/ab", "sdmc:/two/", "ab.nro");
    history_store(path, "http://h/a", "sdmc:/three/", "renamed.nro");

    assert(history_lookup(path, "http://h/a", d, sizeof d, f, sizeof f));
    assert(strcmp(d, "sdmc:/three/") == 0 && strcmp(f, "renamed.nro") == 0);
    assert(history_lookup(path, "http://h/ab", d, sizeof d, f, sizeof f));
    assert(strcmp(d, "sdmc:/two/") == 0);

    FILE *fp = fopen(path, "r");
    int lines = 0; char buf[256];
    while (fgets(buf, sizeof buf, fp)) lines++;
    fclose(fp);
    assert(lines == 2);   /* old line for http://h/a was replaced, not duplicated */
    remove(path);
}

int main(void) {
    test_apache();
    test_nginx_iis_caddy();
    test_url_helpers();
    test_history();
    puts("all listing/history tests passed");
    return 0;
}
