# FindIt

Multithreaded file search engine for Windows, structured as a std-only Rust library (`findit`) with a thin CLI and a JSON-lines sidecar mode (`--serve`) designed for integration into **FXP**.

## Features

- **Recursive multithreaded indexing** using a shared work queue with zero duplicate entries, automatic discovery of all ready fixed drives (`C:\`, `D:\`, `P:\`, `V:\`, etc.), reparse-point/symlink loop avoidance, and graceful handling of access-denied folders.
- **Structured query language** with boolean operators (`AND`/`&&`/implicit space, `OR`/`||`/`|`, `NOT`/`!`/`-`), parentheses, quoted phrases, wildcards (`*`, `?`), and `ext:`, `size:`, `date:`/`dm:`, `path:`, and `type:` filters.
- **Relevance-ranked search** that prioritizes exact/prefix/word-boundary filename matches over path-only matches, handles 0-byte files safely, and supports ascending/descending sort by relevance, name, path, size, modified date, created date, or extension.
- **Three operating modes** in one ~411 KB std-only binary:
  1. Interactive CLI
  2. One-shot CLI (human-readable table or `--json`)
  3. Persistent JSON-lines sidecar (`--serve`) for embedding in desktop apps like FXP

### Performance Architecture

- **Parent-path interning:** Directories are stored once in a compact `DirNode` table; each `FileEntry` stores only its filename and `parent: u32` ID, reconstructing full paths lazily for matching hits.
- **Direct NTFS MFT enumeration (`FSCTL_ENUM_USN_DATA`):** On local NTFS drive roots, FindIt attempts direct MFT enumeration via `kernel32.dll` `DeviceIoControl`. When run without Administrator privileges (`ERROR_ACCESS_DENIED`), it falls back silently to the multithreaded directory walker.
- **Default exclusions:** Skips noisy/system directories by default (`WinSxS`, `$Recycle.Bin`, `System Volume Information`, `node_modules`, `.git`, `Windows\SoftwareDistribution`, `Windows\Temp`, `AppData\Local\Temp`). Override with `--no-default-excludes` or add patterns with `--exclude <PAT>`.
- **On-disk binary cache:** Saves the compact interned index to `%LOCALAPPDATA%\FindIt\index.bin` (versioned `FNDX` format, atomic write) and loads it in milliseconds on subsequent startups. Override with `--cache <PATH>`, `--no-cache`, or `--reindex`.

## Building & Testing

```powershell
cargo test
cargo clippy --all-targets -- -D warnings
cargo build --release
```

The release binary is written to `target\release\findit.exe`.

## CLI Usage

```powershell
# Index all ready fixed drives and open interactive prompt
findit

# Index specific root(s) interactively
findit --root C:\Projects\App --root C:\Work

# One-shot query
findit --root C:\Projects\App --query "ext:cpp,h !test" --sort modified --order desc --limit 25

# One-shot query with JSON output
findit --root C:\Work --query "*.rs" --json

# Persistent JSON-lines sidecar mode (for FXP)
findit --serve --no-auto-index
```

### Interactive Commands

| Command | Description |
| --- | --- |
| `:sort <field>` | Set sort field (`relevance`, `name`, `path`, `size`, `modified`, `created`, `ext`) |
| `:order <asc\|desc>` | Set sort direction |
| `:limit <N>` | Maximum displayed hits (`0` = unlimited) |
| `:scope <PATH\|none>` | Restrict results to a subfolder (or `none` to clear) |
| `:reindex` | Rebuild the in-memory index |
| `:stats` | Print index counts, errors, and build duration |
| `:help` | Show command summary |
| `:quit` / `quit` / `exit` | Exit cleanly (also exits on EOF) |

## Query Syntax

| Syntax | Meaning | Example |
| --- | --- | --- |
| `a b` / `a AND b` / `a && b` | Both terms must match | `report 2026` |
| `a OR b` / `a \|\| b` / `a \| b` | Either term matches | `*.rs \| *.toml` |
| `NOT a` / `!a` / `-a` | Negation | `main !exe -path:target` |
| `(...)` | Grouping (`NOT` > `AND` > `OR`) | `(foo OR bar) ext:cpp` |
| `"..."` | Quoted phrase | `"project notes"` |
| `*`, `?` | Case-insensitive wildcards | `m?in_*.rs` |
| `ext:...` | Extension filter (comma-separated) | `ext:rs,toml` |
| `size:...` | Size filter (`<`, `<=`, `>`, `>=`, `=`, `lo..hi`; `b/kb/mb/gb/tb`) | `size:>10mb`, `size:1kb..50kb` |
| `date:...` / `dm:...` | Modified date (`YYYY-MM-DD`, `today`, `yesterday`, `7d`, `24h`, `a..b`) | `date:>=2026-01-01`, `date:7d` |
| `path:...` | Substring or wildcard against full path | `path:src\engine` |
| `type:file` / `type:dir` | Restrict to files or directories | `type:dir docs` |

## JSON-Lines Sidecar Protocol (`--serve`)

Each request and response is a single JSON object terminated by `\n`:

```json
{"id":1,"cmd":"index","roots":["C:\\Projects\\App"]}
{"type":"progress","files":25000,"dirs":3100,"errors":0}
{"id":1,"type":"ready","files":312,"dirs":28,"errors":0,"cancelled":false,"duration_ms":14}
{"id":2,"cmd":"query","query":"*.h","scope":"C:\\Projects\\App\\src","limit":50,"sort":"name","order":"asc"}
{"id":2,"type":"results","total":13,"truncated":false,"duration_ms":0,"hits":[{"path":"C:\\Projects\\App\\src\\address.h","name":"address.h","size":16246,"modified":1766800000,"created":1766800000,"is_dir":false,"score":150.00}]}
{"id":3,"cmd":"status"}
{"id":3,"type":"status","state":"ready","files":312,"dirs":28}
{"id":4,"cmd":"shutdown"}
{"id":4,"type":"bye"}
```

## FXP Integration

FindIt is bundled with FXP as `bin\findit.exe` and launched by the `Ctrl+Shift+F` search and duplicates panel.

