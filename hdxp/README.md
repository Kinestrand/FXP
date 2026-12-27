# HDXP

HDXP is the disk-space map that comes with FXP. It shows a folder as nested boxes sized by how much space each file and folder takes, so the biggest things stand out. In FXP, right-click a folder and choose **Show usage in HDXP**.

HDXP is part of FXP and is not released on its own. It is covered by the same license as the rest of this repository (`../LICENSE`). Third-party crate and font notices are in `../THIRD-PARTY-LICENSES.txt`.

## Building

`build.bat` in the FXP folder builds HDXP along with FXP when Rust is installed (from rustup.rs), and puts it in `bin\plugins\HDXP`. To build only HDXP, open a terminal in this folder and run:

    cargo build --release

Building on Windows requires the Windows SDK resource compiler (`rc.exe`, included with Visual Studio 2022 or Build Tools C++ workloads). The program appears in `target\release\hdxp.exe`.

## Settings

Click the gear button in the toolbar to change the smallest box shown, box proportions, detail level, zoom speed, shading, VirusTotal options, and file-type colors. UI theme colors and text size follow FXP's `%APPDATA%\FXP\settings.ini`. Changes save on their own to `%APPDATA%\HDXP\hdxp.json`. To run HDXP in portable mode from a USB drive, put a `hdxp.json` next to `hdxp.exe` and it uses that folder for `hdxp.json` and `vt-cache.json`.

## VirusTotal checks

HDXP can look up files on VirusTotal and outline the ones flagged. It runs on demand only, using Windows' built-in `curl.exe`, and sends only SHA-256 file hashes (never file contents). By default it checks program, script, and archive files up to 1 GiB (you can check all file types in Settings).

It needs your own VirusTotal API key or a VTAI agent token. If you enter a key in Settings, it is saved in plain text in `hdxp.json`; if you prefer not to store it on disk, set the `VT_API_KEY` environment variable instead. Lookup verdicts are cached locally in `vt-cache.json`.

## Source files

| File | What it holds |
|---|---|
| `src/main.rs` | the window, toolbar, keys, menus and dialogs |
| `src/scan.rs` | reading folders, sizes on disk, live file change updates |
| `src/treemap.rs` | how the boxes are laid out and drawn |
| `src/filter.rs` | the filter language |
| `src/export.rs` | text export and snapshot files |
| `src/settings.rs` | default settings and file types |
| `src/vt.rs` | VirusTotal lookups |
| `src/shellmenu.rs` | the Windows right-click menu inside HDXP |
| `src/fxp_theme.rs` | theme and font sync from FXP |
