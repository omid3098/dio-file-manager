# Dio File Manager

A fast, light and smooth file manager for Windows, written in C and modelled on GNOME Files (Nautilus).
It is a single executable of under 350 KB.

![A 41-second film of Dio File Manager: Win+E default switch, continuous zoom from icons to list with folder sizes, What Grew drive chips, Disk Tree treemap, Just Made grouped files with Undo, Blink Compare for two pictures, and search from either English or Persian keyboard](docs/media/film.webp)

[Watch the film with sound (MP4)](docs/media/film.mp4)

## Screenshots

![The main window in the dark theme, in grid view: a sidebar with the drives and their fill bars, and a folder of files](docs/media/grid-dark.png)

![The list view with the size of every folder](docs/media/list-sizes-dark.png)

The list view shows the size of each folder, measured in the background.

![The main window in the light theme, in grid view](docs/media/grid-light.png)

The window follows the Windows light or dark setting.

## What it does

- **Fast Preview Mode (Space or right-click Preview):** full-window preview with `Left`/`Right` navigation across items and instant dismissal (`Esc`). Supports images (EXIF orientation, transparency checkerboard, zoom/pan, animated GIF and WebP with adjacent prefetch), multi-page PDFs with Persian/RTL rendering and zoom, vector SVGs with XML source toggle (`V`), direct video and audio playback with scrub bar and metadata in a disposable isolated helper process, fast text/code preview (bounded 256 KB read with Persian/RTL), ZIP archive listings without extraction, folder and shortcut summary cards, Trash preview with Restore, and Delete with Undo without locking files.
- Grid view with four icon sizes and a list view (Name, Size, Modified, Type), joined by one continuous zoom slider, with per-folder view and sort persistence (inherited by subfolders, with Set as Default and Reset).
- In Grid, List, Details and Disk Tree, normal files and folders keep their usual appearance, hidden items look dimmer and system items carry a shield. Recent, Starred and Trash keep the same cues and always show all three groups. The main menu remembers **Show Hidden Files** (Ctrl+H) and **Show System Files** separately.
- Folder sizes in the list view, measured on background threads so the window never waits.
- A disk tree (Ctrl+3, or the third toggle in the view menu): the open folder as a treemap, where each file or folder is a rectangle as big as its share, with the biggest folders opened one level down. Use it to see what fills a drive.
- A sidebar with Recent, Just Made, Starred, Trash, your folders and your drives, each drive with a bar showing how full it is. Add or remove any row. Right-click a drive here or in Other Locations to open it, open a terminal, copy its path, see Windows options and properties, or eject a removable drive.
- Drive growth chips ("What grew"): fixed drives that grew by at least 100 MB show a `+GB` chip and a lighter segment on the bar; clicking it lists which folders grew over the past week.
- Just Made: tracks files created on your fixed drives over the last 24 hours, grouped by folder with file count and total size, with one-key Move to Trash and Undo.
- Copy, move, rename, new folder and Move to Trash with Undo, on worker threads, with a progress ring and a dialog for name conflicts (Replace, Keep Both, Skip).
- Compare two pictures: select two images and choose Compare Pictures to wipe between A and B with a split handle, hold Space to flip, or blink every half second.
- Fast thumbnails in folders with 90,000+ images. Dio decodes visible images first across multiple cores using Windows Imaging Component (WIC), with Windows Shell fallback for videos, PDFs and render formats. It keeps compressed thumbnails in RAM and automatically limits the disk cache in `%LOCALAPPDATA%\dio-file-manager\thumbcache` to 512 MiB.
- Windows app file icons (default on, with a Show App Icons toggle in the main menu) and full Persian right-to-left text shaping and editing.
- Windows shell context menu (`More Options` or `Shift+Right-click`) with cascading submenus (such as 7-Zip and Send to) running in an isolated helper process.
- Fast entrance animations across menus, popovers, dialogs, the narrow sidebar sheet and search, following Windows' reduced-motion setting with zero idle redraws.
- Drag files out to other programs and drop files in.
- Select with a box, with Ctrl and click, or with the keyboard (Ctrl+Space toggles selection in Details view).
- Search inside a folder and everything below it; queries still match when typed on the wrong keyboard layout between English and Persian.
- Right-click a folder or the folder background for Open in Terminal. Other actions include Open With, Properties, Copy Path, and Open File Location for shortcuts.
- The folder you are looking at updates by itself when files are added, renamed or removed.
- Back and forward with Alt+Left and Alt+Right or the mouse buttons. Press Ctrl+L in any view to enter a path, including quoted paths, Windows variables such as `%Temp%` and `%AppData%`, and places such as `shell:Downloads`. A file path opens its folder and selects the file. In a folder, type `cmd` for Command Prompt or `pws` for PowerShell there.
- Built-in verified GitHub release updates with rollback, plus local privacy-safe crash reports.
- Optional: use it as the program Windows opens folders with, Win+E included. It can be switched off again and restores the previous setting exactly.

## Install and start

For Windows (x64), tested on Windows 11 and not yet on Windows 10. There are four ways.

**With your coding agent.** Paste this into Claude Code, Codex or another coding agent. It takes under a minute:

```text
Install and open Dio File Manager on this Windows PC. In PowerShell, run:

irm https://github.com/omid3098/dio-file-manager/releases/latest/download/install.ps1 | iex
```

**Yourself, in PowerShell.** Run the same line. [install.ps1](install.ps1) checks the download against the SHA-256 digest published with the GitHub release before installing or replacing the app. It adds Dio File Manager to your Start menu and opens it. Updates keep your current default file manager setting.

**By hand.** Download `dio-file-manager.exe` from the [latest release](https://github.com/omid3098/dio-file-manager/releases/latest), put it in a folder of your own and run it. Windows may warn you the first time you open an unsigned release.

**From source.** You need:

- Visual Studio 2022 or its Build Tools, with the "Desktop development with C++" workload (the MSVC compiler)
- CMake 3.21 or newer
- Python 3 (standard library only, used by `tools/pack_pe.py` during Release/MinSizeRel builds)
- Git, and an internet connection for the first build: it downloads the UI library the app is built on, [CUI](https://github.com/yappologistic/CUI) (MIT licence), at a fixed commit

Build, from a PowerShell window in the repository folder:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config MinSizeRel --target dio-file-manager -j 8
```

The build fails if the executable grows to 350,000 bytes or more. You can already run it from `build\MinSizeRel\dio-file-manager.exe`.

To install it for your Windows user (no administrator rights needed), copy it to a folder of your own and add a Start menu entry:

```powershell
$install = Join-Path $env:LOCALAPPDATA 'Programs\Dio File Manager'
New-Item -ItemType Directory -Force $install | Out-Null
$exe = Join-Path $install 'dio-file-manager.exe'
Copy-Item -LiteralPath 'build\MinSizeRel\dio-file-manager.exe' -Destination $exe -Force
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut((Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Dio File Manager.lnk'))
$shortcut.TargetPath = $exe
$shortcut.WorkingDirectory = $install
$shortcut.IconLocation = "$exe,0"
$shortcut.Save()
```

Then open **Dio File Manager** from the Start menu. New windows open in Home by default.
To start somewhere else, open a folder and choose **Main Menu → Start in This Folder**.
Choose the checked item again to return to Home. An explicit destination always takes priority.

The version at the bottom of the sidebar changes to **Update** with the new version number when a release is available.
After the download is verified, the teal **Restart to update** button opens the restart dialog.

To update while a window is open, rename the running `dio-file-manager.exe` to `dio-file-manager.old.exe`, then copy the new one to the normal path.

### Default file manager

Open the main menu (≡) and choose **Use as Default File Manager**. Folders open in Dio right away. Sign out and back in for Win+E.

To opt in during installation, pass `-Default` when you run a local copy of `install.ps1`. For the one-line installer, set `$env:DFM_INSTALL_DEFAULT = '1'` first.

To turn it off, clear the same option. For a PowerShell installation you can also run this command. If you installed by hand, use the path to your copy.

```powershell
& "$env:LOCALAPPDATA\Programs\Dio File Manager\dio-file-manager.exe" --default-fm off
```

If Win+E still fails after an interrupted setup, turn off Default File Manager, then run the same command with `reset-wine` in place of `off`. Sign out and back in so Explorer reads the change. If Dio still holds Win+E, sign out and back in before retrying the command.

### Uninstall

1. Turn off **Use as Default File Manager**. If turning it off reports an error, run the `--default-fm off` command above before removing the app.
2. Close Dio File Manager. If you manually replaced the executable just before turning off the default, sign out and back in so that executable can finish cleanup. Delete the installed folder `%LOCALAPPDATA%\Programs\Dio File Manager` and the **Dio File Manager** shortcut in your Start menu's Programs folder (`shell:Programs`). For a manual install, delete the executable from the folder you chose.
3. If Dio still handles Win+E, it opens Explorer until Explorer restarts. If you sign out first, cleanup runs at your next sign-in.
4. To remove your saved settings and history too, delete `%APPDATA%\dio-file-manager`. To clear the thumbnail cache, delete `%LOCALAPPDATA%\dio-file-manager\thumbcache`.

### Command line

- `--path DIR` starts in a folder.
- `--view grid` or `--view list` picks the view; `--theme light` or `--theme dark` picks the theme.
- `--shot OUT.png` draws the window into a picture file without showing it. It also takes `--size WxH` and `--select NAME`.
- `--default-fm on` makes Dio the default file manager, including Win+E. `--default-fm off` restores the previous settings. `--default-fm status` exits with 0 while it is on.
- `--default-fm reset-wine` removes E from Windows' disabled hotkeys after Default File Manager is off and Dio has released Win+E. Sign out and back in for the change to take effect.

## Development

The code is in `src/`. The window is built with CUI; the file work (copying, trashing, searching, folder sizes) lives in separate modules that never call the UI library.

`tests/` holds console tests, which build with the app and run with CTest (`ctest --test-dir build -C MinSizeRel`), and real-input checks that drive the window with Win32 mouse and keyboard messages on a hidden desktop. Those checks use helper tools that are not in this repository, so for now they only run on the author's machine. They keep their files under `.agent-work/`, which git ignores.

Releases are automatic. A push to `main` that changes `src/`, `CMakeLists.txt`, `cmake/`, `tools/pack_pe.py` or `install.ps1` builds the app, runs the console tests, and, when they pass, publishes the next patch version (`v0.1.3` after `v0.1.2`) as a GitHub release with `dio-file-manager.exe` and `install.ps1` attached. The install line above always takes the newest release. A push that only touches docs, the README, the film source, tests or `.github/` releases nothing. The workflow is `.github/workflows/release.yml`; it can also rebuild an existing tag by hand.

## Code signing policy

Published releases are currently unsigned. [SignPath Foundation](https://signpath.org/) declined the application for free open-source code signing for now because, in their view, the project is not yet large or established enough to qualify. The plan is to reapply once the project grows.

Omid Saadat (@omid3098) is the committer, reviewer and approver. GitHub Actions builds official release binaries from this repository using the [release workflow](.github/workflows/release.yml).

Dio File Manager does not collect telemetry, analytics or personal data. It connects to GitHub Releases to check for updates and to download updates you choose to install.

## License

MIT. See [LICENSE](LICENSE).
