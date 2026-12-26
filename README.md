# NX Simple Downloader

A Nintendo Switch homebrew application that reads a list of downloads from a `.ini` configuration file. Pick an entry on the Switch, press **A**, and the file is fetched over HTTP or HTTPS and saved to its predefined directory on the SD card — overwriting any existing file.

Since v1.2.0 an entry can also browse a web server's directory listing, so you can pick any file on the server and choose where to save it.

![NX Simple Downloader](store/screenshot.jpg)

## Features

- **Multiple downloads** — list up to 20 entries in `config.ini` and choose one on the Switch
- **Directory browser** — browse a web server's directory listing, pick any file, and choose where to save it; the target is remembered per file
- **HTTP & HTTPS** support via libnx BSD sockets and the native Switch SSL service
- **No external portlibs required** — no libcurl, no mbedtls package; everything is built on libnx alone
- **Automatic redirects** — follows up to 5 HTTP 3xx redirects
- **Progress bar** with KB counter and percentage (when Content-Length is known)
- **Chunked transfer** (Transfer-Encoding: chunked) support
- **Self-signed certificate** support via `ssl_verify = false`
- **SD card enforcement** — the app refuses to write anywhere other than `sdmc:/`, protecting the Switch NAND from accidental or malicious writes
- **Path traversal protection** — `..` sequences in `destination` and `filename` are rejected

## Download

Get the latest `NXSimpleDownloader.nro` from the [releases page](https://github.com/Mayo0x0/NXSimpleDownloader/releases/latest). To build it yourself, see [Building](#building).

## Requirements

- [devkitPro](https://devkitpro.org/) with `devkitA64` and `libnx`
- No additional portlibs needed

## Building

```bash
# Set the devkitPro environment (adjust path if needed)
export DEVKITPRO=/opt/devkitpro
export DEVKITA64=$DEVKITPRO/devkitA64
export PATH=$DEVKITPRO/tools/bin:$DEVKITA64/bin:$PATH

make
```

This produces `NXSimpleDownloader.nro`.

## Installation

1. Copy `NXSimpleDownloader.nro` to your SD card:
   ```
   sdmc:/switch/NXSimpleDownloader/NXSimpleDownloader.nro
   ```

2. Create the configuration file at:
   ```
   sdmc:/switch/NXSimpleDownloader/config.ini
   ```
   See [config.ini.example](config.ini.example) for the full reference.

   > If `config.ini` is missing, the app creates a template automatically on first launch.

## Configuration

Each `[section]` is one download entry. The section name is the label shown in the list, so give every entry a unique name.

```ini
[My App]
; Full URL of the file to download
url         = https://example.com/myupdate.nro
; Target directory on the SD card (must start with sdmc:/)
destination = sdmc:/switch/MyApp/
; Filename to save as (overwrites any existing file)
filename    = myupdate.nro
; SSL certificate verification for HTTPS (default: true)
;   false = skip verification, accepts self-signed certificates
; ssl_verify = false

[Local Server]
url         = http://192.168.1.10/tools/mytool.nro
destination = sdmc:/switch/MyTool/
filename    = mytool.nro
```

Configs from v1.0.x with a single `[downloader]` section still work; they simply show one entry.

### Browsing a web server directory

Set `browse = true` to list all files and folders of a directory instead of downloading one fixed file. The web server must have directory listing enabled (Apache `Options +Indexes`, nginx `autoindex on`, IIS directory browsing, Caddy `file_server browse`, `python -m http.server`).

```ini
[My Server]
url         = http://192.168.1.10/files/
browse      = true
; Suggested target directory for files without history (default: sdmc:/)
destination = sdmc:/switch/
```

Open folders with `A`, go back with `B`. When you pick a file, the on-screen keyboard asks for the target directory and the file name. After a successful download both are saved per file URL in `sdmc:/switch/NXSimpleDownloader/history.txt`, so the next download of the same file is prefilled with them. The same security checks as for fixed entries apply to what you type.

Supported listing formats: Apache, nginx, lighttpd, IIS, Caddy and `python -m http.server`. Sort links, the parent-directory link and links to other servers are hidden.

Limits: at most 256 items per folder are shown, and the listing page is loaded into memory as a whole.

### Options (per entry)

| Key | Required | Default | Description |
|-----|----------|---------|-------------|
| `url` | Yes | — | Full HTTP or HTTPS URL |
| `destination` | Yes (not for `browse`) | — | Target directory, must start with `sdmc:/` |
| `filename` | Yes (not for `browse`) | — | Output filename |
| `ssl_verify` | No | `true` | Set to `false` to accept self-signed certificates |
| `browse` | No | `false` | Set to `true` to browse the directory listing at `url`; `filename` is not used and `destination` is only the suggestion |

## Security

| Check | Details |
|-------|---------|
| SD card only | `destination` (and the directory typed while browsing) must start with `sdmc:/` — writing to NAND (`bis:/`) or any other mount point is rejected |
| No path traversal | `..` segments in `destination` and `filename` are blocked, including keyboard input while browsing |
| Filename safety | `/` and `\` characters in `filename` are not allowed |

## Controls

| Button | Action |
|--------|--------|
| Up / Down | Select an entry or file |
| `A` | Download the selected entry, or open a folder / pick a file while browsing |
| `B` | Return to the list after a download, or go up one folder while browsing |
| `+` | Exit the app |

## How It Works

```
config.ini  ──►  list of entries ──► select + [A]
                      │
        (browse entry: load directory listing,
         pick a file, type folder + file name)
                      │
                 socket connect (TCP)
                      │
              ┌───────┴────────┐
           HTTP              HTTPS
         (port 80)         (port 443)
              │          libnx SSL service
              │          (system CA store)
              └───────┬────────┘
                 GET request
                      │
               parse response
             (headers + body)
                      │
              write to sdmc:/
                      │
     (browse entry: remember folder + name
              in history.txt)
```

## License

[PolyForm Noncommercial License 1.0.0](LICENSE) — © 2026 Mayo0x0
