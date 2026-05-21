#pragma once
#include <stdbool.h>

/*
 * Simple HTTP/HTTPS file downloader for Nintendo Switch.
 * Uses libnx BSD sockets and the native SSL service.
 * No libcurl or external portlibs required.
 *
 * url        - Target URL (http:// or https://)
 * out_path   - Output path (overwrites existing file)
 * ssl_verify - true  : verify certificate against system CA store (default)
 *              false : disable certificate verification (self-signed allowed)
 *
 * Returns the HTTP status code (e.g. 200), or -1 on connection error.
 */
int http_download(const char *url, const char *out_path, bool ssl_verify);
