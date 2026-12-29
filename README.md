# FXP
Native Win32 + Direct2D dual-pane file manager for Windows.

## Download

Download the latest portable ZIP (`FXP-0.2.0-win64.zip`) from the [Releases](https://github.com/Kinestrand/FXP/releases/latest) page, extract the `FXP` folder anywhere, and run `FXP.exe`. `FXP.exe`, `findit.exe`, and `hdxp.exe` link the C runtime statically, so no installer or Visual C++ Redistributable is required.

Note: Release binaries are currently unsigned, so Windows SmartScreen may show a warning on first run (choose **More info** and **Run anyway**, or build from source below).

## Requirements and building

FXP runs on 64-bit Windows 10 and 11 only.

To build it, install Visual Studio 2022 (Community, Professional, Enterprise, or Build Tools) with the "Desktop development with C++" workload and a Windows 10/11 SDK, then run `build.bat`. The build writes a portable distribution to `bin\`: copy the entire `bin\` folder anywhere and run `FXP.exe`. `FXP.exe`, `findit.exe`, and `hdxp.exe` link the C runtime statically, so no Visual C++ Redistributable is required. `tests\run.bat` builds and runs the offline C++ tests.

FXP bundles two optional Rust sidecars that `build.bat` builds automatically when Rust is installed (from rustup.rs):

- FindIt (`findit\`), built to `bin\findit.exe`, powers the fast indexed search and duplicate finder panel (`Ctrl+Shift+F`).
- HDXP (`hdxp\`), built to `bin\plugins\HDXP\hdxp.exe` with a relative `bin\plugins\hdxp.ini`, is a disk-space map opened from **Show usage in HDXP** on a folder's right-click menu.

Without Rust, FXP still builds and runs without those sidecars.

To open folders in FXP instead of File Explorer, use **Preferences > Open folders with** inside FXP. Alternatively, edit the two paths in `tools\FXP-as-folder-handler-ON.reg` to point to your `FXP.exe` and import it; `tools\FXP-as-folder-handler-OFF.reg` undoes it.

## Keys

Arrows move, type letters to jump to a file or folder (type "re" quickly to reach "report"; press one letter repeatedly to cycle), Tab switch panel, Enter open, Backspace up, / filter, Space preview, Ctrl+F search, Ctrl+Shift+F fast indexed search and duplicate finder, Ctrl+L path, Ctrl+T/W tabs, Ctrl+Shift+N new folder, Delete to Recycle Bin, Shift+Delete permanent delete, Ctrl+F6 copy, Shift+F6 move, Ctrl+, preferences.

## Working with files across folders

- Press **F9** with two ordinary folder panes open to compare their top-level contents. Choose a result group to select its files in a pane. Press **Ctrl+F6** to copy the reviewed selection to the other pane.
- Select two or more files in one folder and press **F2** for batch rename. Review the proposed names before applying. F2 on one file still opens the inline rename field. On a slow network share, Preview and Apply can pause the dialog while Windows checks or renames files.
- Press **Ctrl+M** to link the active folder tabs. Opening a matching subfolder follows it on the other side. Press Ctrl+M again to unlink. Compare folders and Linked browsing are also on the pane's blank-space context menu.
- Right-click selected files and choose **Add to collection** to gather references across folders. Use **Open collection** on a pane's blank-space menu to return to them. Press **Delete** in a collection to remove its selected references. Collections last for the current FXP session.

## Fast search and duplicate finder

Press **Ctrl+Shift+F** to open the FindIt panel on the current folder. FindIt indexes local fixed drives in the background, caches the index on disk, and supports boolean operators (`AND`, `OR`, `NOT`), quoted phrases, wildcards (`*`, `?`), and filters such as `ext:`, `size:`, `date:`, `path:`, and `type:`.

Results can be shown in Explorer-style views. Switch to **Duplicates** mode, or apply the duplicates filter directly to your current search results, to find exact byte-for-byte duplicate files sorted by wasted space. Use **Keep newest**, **Keep oldest**, or **Keep shortest** to mark extras while keeping at least one copy, then send selected extras to the Recycle Bin or replace them with same-volume hard links.

## Address bar

Press **Ctrl+L** to edit the path directly. The address bar resolves standard paths, environment variables, `shell:` folder names, CLSIDs, `file:` URIs, `~`, friendly folder names, UNC network paths, ZIP folders, and `.lnk` folder shortcuts.

## Bug reports and feature requests

Click **Report bug / feature** in the sidebar to send a summary, details, and optional contact address directly to Kinestrand. Reports are sent only when you click Send; FXP does not collect automatic telemetry.

## AI folder designs

Right-click a folder, choose **Folder icon...**, choose **Generate with AI...** and describe the design. The finished picture opens in the icon creator, where you pick a style and choose **Save and apply**. No API key is needed, and FXP never sees your password or sign-in token.

### ChatGPT

One-time setup:

1. Install OpenAI's [Codex CLI](https://developers.openai.com/codex/cli). With Node.js that is `npm install -g @openai/codex`.
2. In FXP, choose **Make with ChatGPT**. If Codex isn't signed in, a browser window opens for your ChatGPT sign-in. Finish it, then choose the button again.

Codex stores the sign-in on your PC under its own folder. Each image counts against your ChatGPT plan's Codex usage limits, and OpenAI decides whether your plan includes image generation. FXP removes `OPENAI_API_KEY` and `CODEX_API_KEY` from what it passes to Codex, so a key set on your PC is not billed. If your Codex is signed in with an API key, FXP stops and says so, and leaves that sign-in alone; run `codex logout`, then choose **Make with ChatGPT** again.

## License

FXP is free for personal and other noncommercial use, including schools, charities, public research and government, under the [PolyForm Noncommercial License 1.0.0](LICENSE). Commercial use requires a license from Kinestrand LLC: write to office@kinestrand.com.

Third-party open-source notices for bundled components (including Rust crates and default fonts used by FindIt and HDXP) are listed in [THIRD-PARTY-LICENSES.txt](THIRD-PARTY-LICENSES.txt).

Outside code contributions are not accepted at this time.
