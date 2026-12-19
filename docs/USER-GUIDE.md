# FreeRAR GUI — User guide

`freerar-gui` is the desktop face of FreeRAR: a Qt 6 / QML application with a
**plain 7-Zip-style archive-manager layout** (menu bar, toolbar, address bar,
file table, status bar), powered by the same Rust engine as the `frar` CLI.

```
┌──────────────────────────────────────────────────────────────────────┐
│ File  Archive  View  Tools  Help                                     │
├──────────────────────────────────────────────────────────────────────┤
│ [+]    [▸]    [↓]    [✓]    [i]   │ [⚙]                     [☾/☀]      │
│ New    Open   Extract Test   Info │ Settings                Theme     │
├──────────────────────────────────────────────────────────────────────┤
│ [↑ Up]  archive.zip › docs › images          [Search archive…]       │
├──────────────────────────────────────────────────────────────────────┤
│ Name                                          Size   Type   Modified  Mode │
│ D  images/                                           Folder  …       drwx…│
│ F  readme.txt                                 2.1 KiB TXT file …    -rw… │
├──────────────────────────────────────────────────────────────────────┤
│ 12 entries, 8 files, 3 folders, 1 symlinks · 36 MiB uncompressed …   │
└──────────────────────────────────────────────────────────────────────┘
```

---

## 1. Starting

- Launch **FreeRAR** from the application menu (installed by `make install`), or
- run `freerar-gui [archive]`, or
- drag & drop an archive on the window, or drop loose files to start a new
  archive.

---

## 2. Window layout

### Menu bar

Hovering or opening a top-level menu (File / Archive / View / Tools / Help)
highlights it in Breeze blue with white text; dropdown entries highlight with
the theme row color.

| Menu | Items |
|---|---|
| **File** | New Archive… (Ctrl+N), Open Archive… (Ctrl+O), Open Recent ▸, Close Archive (Ctrl+W), Quit (Ctrl+Q) |
| **Archive** | Extract… (Ctrl+E), Extract Here, Extract to "<folder>\", Test (Ctrl+T), Add Files…, Delete Selected, Archive Information…, Checksum (SHA-256)… |
| **View** | Refresh, Clear Search, Light Theme / Dark Theme / System Theme, Compact Rows |
| **Tools** | Settings… (Ctrl+, or Ctrl+P) |
| **Help** | About FreeRAR |

### Toolbar

Flat grey buttons with a small glyph and label: **New**, **Open**, **Add**,
**Extract**, **Test**, **Delete**, **Info**, **Settings**, and a quick
**Dark/Light** theme toggle on the right. No hover animation or hover highlighting; only a
pressed state. Disabled buttons dim when no archive is open or a task is
running.

### Address bar

Shown when an archive is open: **↑ Up**, clickable breadcrumb segments (archive
name › folder › subfolder…), and a **Search archive…** box that filters across
the whole archive by case-insensitive substring (Esc clears).

### File table

Classic columns: **Name**, **Size**, **Type**, **Modified**, **Mode**.

- Folders sort first and end with `/`; no icons or badges — Type and Mode
  columns carry the metadata.
- Click a column header to sort by it (click again to reverse; ▲/▼ shown;
  folders stay first). Click a row to select it. Double-click a folder to
  enter it; double-click a file to open the in-app **Preview** (§5). Implicit
  folders (archives without explicit directory entries) appear automatically.
- Right-click a row for a context menu: **View / Preview**, **Extract…**,
  **Extract This File As…**, **Delete from Archive…**.
- Selected row uses the classic selection highlight; alternating rows and a
  softer hover highlight help tracking across columns.
- Long names are elided in the middle.

### Status bar

- Left: selected path, or the archive summary
  (`N entries · F files · D folders · S symlinks · X uncompressed`), or
  `Ready — no archive open`.
- Right: during operations the task title, progress bar, per-entry status and
  **Cancel**; otherwise `Compressed: X`.

### Welcome screen

With no archive open: FreeRAR title, **Open Archive…** and **New Archive…**
buttons, supported formats line, and a **Recent archives** list (last 4,
click to reopen).

---

## 3. Built-in file manager

Every file/folder picker is FreeRAR’s own themed dialog instead of the OS/Qt
fallback (important on non-portal desktops such as dwm):

- **Places sidebar**: Home, Desktop, Documents, Downloads, Pictures, Music,
  drives (Windows) or Filesystem root (Unix).
- **Separate OS window**: all dialogs (file manager, Extract, Create, Settings,
  Preview, Password, message boxes) open as their own windows, centered over
  the main window, with normal window titles. The file manager can be moved by
  its heading bar or the window manager, and resized with the bottom-right
  grip.
- **Breadcrumb path bar** with **↑ Up**; in-folder **filter** box; **Hidden**
  toggle; **Archives only** toggle for Open Archive.
- Double-click folders to enter; single-click to select; double-click a file
  (or select then press **Open**) to accept.
- **Add Files** supports multi-select (click to toggle; footer shows count).
- **Save Archive As** and **Extract As** include a **File name** field.
- **Add Folder** / **Choose Destination Folder** accept the current folder
  with **Select Folder**.

Used by: Open Archive, Save Archive As, Add Files, Add Folder, Extract
destination Browse…, Extract As….

---

## 4. Creating an archive

**New Archive…** opens the Create Archive dialog:

1. **Archive file** — destination; **Browse…** opens the built-in file manager.
   A known archive extension is rewritten when the format changes; a missing
   extension is appended.
2. **Format** — 7z (default), ZIP, JAR, TAR, tar.gz, tar.xz, tar.bz2, tar.zst,
   tar.lz4, gz, bz2, xz, zst, lz4, cpio, ar, iso, xar, and the native FreeRAR .fr format (levels 1–4 fast FR-LZ, 5–9 high-compression FR-X). Single-file formats
   (`gz`, `bz2`, `xz`, `zst`, `lz4`) require exactly one file (shown as a hint).
3. **Compression** slider 0–9: Store only / Fastest / Fast / Normal / Better /
   Maximum.
4. **Exclude** — comma-separated globs (`*.tmp, .git, node_modules`).
5. **Follow symlinks** — store target files instead of link entries.
6. **Password protection** — ZIP and JAR only: password + confirm, strength
   indicator, **AES-256 (strong, recommended)** or **ZipCrypto (legacy, weak)**.
   Leave empty for an unencrypted archive. File names stay visible in ZIP
   headers; contents are encrypted.
7. **Items to archive** — Add Files… / Add Folder… / Remove / Clear.
8. **Create Archive** — validates, shows status-bar progress, and opens the new
   archive on success.

JAR creation adds `META-INF/MANIFEST.MF` (and `META-INF/`) automatically unless
your inputs already contain one.

---

## 5. Preview without extracting

Double-click a regular file (or symlink target):

- Runs the engine’s `read_entry` in memory (up to 64 MiB) — nothing is written
  into your folders.
- **Images** (PNG, JPEG, WebP, GIF, BMP, ICO, SVG where supported) render
  scaled-to-fit from a temporary preview copy.
- **Text-like** files (`.txt .md .json .xml .csv .log .ini .yml .toml .html
  .css .js .ts .c .cpp .h .rs .py .sh .java .go .sql .svg …`, or anything
  without NUL bytes up to 8 MiB) open in a read-only selectable text view
  (first 2 MiB shown; truncation notice if clipped).
- **Other binaries** show a hex dump (first 256 KiB) with ASCII gutter.
- Header shows name and `size · type · modified`; short of space? Scroll.
- Footer: **Extract As…** (streams the full entry to a chosen file — works
  beyond the preview cap), **Open with Default App** (extracts that one entry
  to a private temp folder and asks the OS to open it), **Close** / Esc.

Encrypted entries prompt **Preview password** (echo-off); on success the
password is kept in memory only until you switch archives. Wrong passwords show
“Wrong password — please try again.”

---

## 6. Extracting, adding and deleting

Quick actions in the **Archive** menu: **Extract Here** (into the archive's own
folder), **Extract to "<folder>\"** (into a folder named after the archive),
**Add Files…** and **Delete Selected** (toolbar **Add** / **Delete**). Add and
Delete rewrite the archive via a temp directory; encrypted ZIP/JAR stay
encrypted with the session password (you are prompted when needed).
**Checksum (SHA-256)…** prints the archive's SHA-256.

**Extract…** (Ctrl+E) opens the Extract dialog:

| Field | Meaning |
|---|---|
| Destination folder | Defaults to the archive path without its extension; Browse… uses the built-in file manager |
| If a file already exists | Ask (default), Overwrite, Skip, Rename (`name (1).ext`) |
| Extract only the selected item | Enabled when a row is selected (checked by default); selecting a folder extracts its children |
| Preserve permissions and modification times | Checked by default |
| Do not create symlinks | Skips symlink entries (useful for untrusted archives) |
| Password | Shown when the archive has encrypted entries; prefilled from the session if known |

**Overwrite prompt** (Ask): modal question with file name, full path and
incoming size, buttons **Overwrite**, **Overwrite All**, **Rename**, **Skip**
(default).

**Cancel** stops at the next chunk, removes the partially written current file
and leaves finished entries in place.

**Safe limits** from Settings (max entries / total size / single-file size)
abort extraction when exceeded.

---

## 7. Testing & archive information

- **Test** reads every entry and verifies CRC/checksum/AES authentication. For
  encrypted archives without a session password a **Password Required** dialog
  appears first. Result is reported in a dialog (`Test passed — N entries, X of
  data checked`) or an error dialog naming the failing entry.
- **Info** (toolbar or Archive → Archive Information…) shows archive name,
  format, entry counts, uncompressed/compressed sizes, ratio, encrypted count
  and current selection.

---

## 8. Settings

Saved with `QSettings` under the FreeRAR organization:

- **Appearance**: Theme (System / Light / Dark), Compact mode (denser rows and
  tighter spacing). Themes are also switchable from the View menu and the
  toolbar toggle.
- **Extraction defaults**: existing-files policy, preserve permissions/times,
  no-symlinks default.
- **Safe extraction limits**: max entries, max total size (MiB), max single
  file size (MiB); `0` = unlimited.

The interface follows KDE Ark / Breeze styling with a 7-Zip-style layout:
slightly rounded corners (cards 8 px, buttons/inputs 6 px, rows 4 px, dialogs
10 px), flat grey buttons, Breeze blue selection (#3DAEE9), Light and Dark
palettes, no hover effects or animations. Liquid Glass was removed.

---

## 9. Keyboard shortcuts

| Shortcut | Action |
|---|---|
| Ctrl+N | New Archive… |
| Ctrl+O | Open Archive… |
| Ctrl+E | Extract… |
| Ctrl+T | Test archive |
| Ctrl+W | Close archive |
| Ctrl+Q | Quit |
| Ctrl+, / Ctrl+P | Settings |
| Ctrl+F | Focus archive search |
| Esc | Close dialog / clear search field |
| Enter | Accept default button in dialogs / confirm filename field |

Drag & drop: drop a single archive to open it; drop anything else to open the
Create dialog prefilled with those paths.

---

## 10. Troubleshooting

| Symptom | Fix / cause |
|---|---|
| “Could not open …” | Not an archive, truncated, or an encrypted 7z/RAR whose data libarchive cannot decrypt. Run `frar t` for details. |
| Encrypted entries show `E` but extraction fails | Wrong/missing password, or non-ZIP encrypted format (only ZIP/JAR decryption is built in). |
| Window borders look square under dwm/i3 | Window decorations belong to the window manager. FreeRAR’s interior surfaces, table, buttons and dialogs are rounded regardless. |
| Qt platform plugin error on Linux | Install `qt6-wayland` or `qt6-base` platform plugins; `QT_QPA_PLATFORM=xcb` as fallback. |
| GUI fails to start: missing `libfreerar_ffi.so` | Keep it next to the binary (CMake copies it) or install with `make install`. |
| GUI did not build | Install Qt 6 Quick/QuickControls2/Gui/Widgets development packages and CMake 3.16+; see [BUILDING.md](BUILDING.md). |
