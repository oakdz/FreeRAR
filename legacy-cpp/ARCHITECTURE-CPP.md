# Architecture

FreeRAR is three thin layers around one engine. The CLI and the GUI never
duplicate archive logic; they translate user input into the core API and render
the results.

```
        ┌──────────────────────┐      ┌───────────────────────────┐
        │  freerar (CLI)          │      │  freerar-gui (Qt 6 Widgets)  │
        │  src/cli/main.cpp    │      │  src/gui/*                │
        └──────────┬───────────┘      └────────────┬──────────────┘
                   │                               │
                   └───────────────┬───────────────┘
                                   ▼
                 ┌────────────────────────────────────┐
                 │  freerar::core  (src/core/freerar.h)     │
                 │  list / extract / create / test    │
                 └────────────────┬───────────────────┘
                                  ▼
                 ┌────────────────────────────────────┐
                 │  libarchive  +  std::filesystem    │
                 └────────────────────────────────────┘
```

| File | Responsibility |
|---|---|
| `src/core/freerar.h` | Public API: enums, option/result structs, helper declarations. No Qt, no CLI dependencies. |
| `src/core/freerar.cpp` | All archive I/O: libarchive handles, path sanitisation, metadata, progress/cancel, overwrite policy, temp-file + rename. |
| `src/cli/main.cpp` | Argument parsing, human-readable output, TTY progress line, interactive overwrite prompt, SIGINT handling. |
| `src/gui/main.cpp` | `QApplication` setup, Fusion style, generated window icon, optional archive argument. |
| `src/gui/main_window.{h,cpp}` | Menus, toolbar, table view, drag-and-drop, dialogs, worker lifecycle, overwrite prompt bridge, double-click preview. |
| `src/gui/archive_model.{h,cpp}` | `QAbstractTableModel` over `std::vector<freerar::Entry>`; display, icons, sort keys, tooltips. |
| `src/gui/dialogs.{h,cpp}` | `CreateDialog` and `ExtractDialog`, plus extension helpers shared with drag-and-drop. |
| `src/gui/worker.{h,cpp}` | `QThread` subclass running one core call, emitting throttled progress and completion. |
| `tests/run_tests.sh` | End-to-end CLI suite (91 assertions). |
| `tests/gui_smoke.cpp` | Headless harness that opens an archive, loads the model, instantiates both dialogs and can save screenshots. Not installed. |

---

## Core API

```cpp
namespace freerar {
  ListResult list(const std::string& archive, const ProgressFn& progress = {});
  Result extract(const std::string& archive, const ExtractOptions&,
                 const ProgressFn& progress = {}, const OverwriteFn& ask = {});
  Result create(const std::string& archive, const std::vector<std::string>& inputs,
                const CreateOptions&, const ProgressFn& progress = {});
  Result test(const std::string& archive, const ProgressFn& progress = {});
}
```

**Errors are values.** No exception crosses the API boundary. Each call returns
`Result { ok, cancelled, error, entries, skipped, bytes }` (or `ListResult`
with the entry vector and total size). libarchive is only ever touched through
the functions in `freerar.cpp`, each holding its handle in an RAII guard
(`ReadGuard` / `WriteGuard`).

**Progress and cancellation.** A `ProgressFn` receives
`{entry_index, entry_count, bytes_done, bytes_total, current}` and returns
`bool`. Returning `false` cancels. The core cleans up what it was doing
(removes the partial output file for create, removes the current half-written
file for extract) and returns with `cancelled = true`, `ok = false`,
`error = "Cancelled"`.

**Overwrite policy.** `OverwritePolicy` is `Ask`, `Overwrite`, `Skip` or
`Rename`. When policy is `Ask` and a target exists, the core calls the optional
`OverwriteFn(path, incoming_size)` and honours the concrete policy it returns
(an `Ask` return is treated as `Skip`). The CLI supplies a terminal prompt; the
GUI supplies a blocking call back to the main thread. Non-interactive callers
can pass `Skip` or `Overwrite` directly.

**Paths are UTF-8 strings.** Conversion to `std::filesystem::path` happens via
`fs_from_utf8` / `fs_to_utf8` (C++17 `u8path` / C++20 `u8string` aware). On
Windows, libarchive’s `_w` open variants are used so non-ASCII archive paths
work.

**Metadata.** Creation takes permissions and modification time from
`std::filesystem::file_status` / `last_write_time`; extraction applies them
after writing each file, and defers folder metadata until the end (deepest
first).

---

## Operation flows

### list

1. `archive_read_support_filter_all()` + `archive_read_support_format_all()`.
2. Walk headers with `archive_read_next_header` (payloads are skipped by
   libarchive).
3. Collect path, size, mtime, mode, type, encryption flag, symlink target.
4. Progress reports entry index; cancelling returns `ok=false`.

### extract

1. Create destination folder.
2. Best-effort pre-scan with `list()` to obtain `bytes_total` and entry count
   (purely for progress display; failure does not block extraction).
3. For each header:
   - sanitise path (`sanitize_entry_path`); skip on failure;
   - apply include patterns; skip non-matches;
   - **directory** → `create_directories`, remember for deferred metadata;
   - **symlink** → validate target stays inside; prepare target per overwrite
     policy; `create_symlink`; failures are counted as skipped;
   - **hard link** → sanitise reference, require existing target inside
     destination, `create_hard_link`;
   - **regular file** → prepare target per overwrite policy, stream
     `archive_read_data` → `std::ofstream` in 64 KiB chunks, reporting progress
     and honouring cancel; on error/cancel remove the partial file; apply
     metadata.
4. Apply deferred directory metadata.

### create

1. Collect items: for each input path, walk recursively with
   `std::filesystem::directory_iterator` (children sorted for determinism),
   respecting exclude globs and the dereference setting. Symlinks become
   symlink items unless `-L`; FIFOs/sockets/devices are ignored. Duplicate
   top-level names are uniquified (`name (1)`).
2. Sum regular-file sizes for progress totals.
3. Configure libarchive: format + filter + compression options from
   `CreateOptions`.
4. Open a temporary sibling file `archive + ".part-<steady_clock ticks>"` so a
   failed or cancelled run never leaves a half-written archive under the real
   name.
5. For each item write the header and, for regular files, stream the file in
   64 KiB chunks through `archive_write_data`, honouring cancel. If a file
   shrinks mid-read, pad with zeros so the declared size stays consistent.
6. `archive_write_close` (errors surfaced), free, then `rename` the temp file
   over the destination (Windows: remove destination first if needed).
7. On any failure/cancel: close, free, delete the temp file.

### test

Opens the reader, iterates every header and drains every payload through
`archive_read_data`, treating any negative return as a checksum/format failure
with the entry name in the message.

---

## Security-critical helpers

| Helper | Role |
|---|---|
| `sanitize_entry_path` | Converts archive name to a safe relative path or rejects it. |
| `symlink_stays_inside` | Lexical containment check for symlink targets. |
| `unique_name_utf8` | Pick first free `stem (N).ext` for rename policy. |
| `matches_any` / `glob_match` | Wildcard matching for include/exclude patterns; `=` prefix means literal path plus children. |

Details and threat model: [SECURITY.md](SECURITY.md).

---

## GUI threading model

- There is exactly **one** `Worker` at a time. The main window owns it, disables
  archive actions and enables the status-bar Cancel button while it runs.
- `Worker::run()` calls the core function with a progress lambda that emits
  `Worker::progress` at most every 50 ms (or on the final entry). Qt queues
  the signal to the main thread, which updates the progress bar.
- `Worker::done` is emitted before the thread exits; `QThread::finished` is
  connected to `MainWindow::onWorkerFinished`, which calls `wait()`, moves the
  result out, deletes the worker and updates the UI. Result fields are read
  only after the thread has finished.
- **Overwrite prompt from the worker:** the extract worker’s `askFn` runs on
  the worker thread and calls
  `QMetaObject::invokeMethod(main_window, […promptOverwrite…], Qt::BlockingQueuedConnection)`.
  The lambda executes on the main thread, shows the modal question and returns
  the chosen policy to the waiting worker. Because the main thread is in its
  event loop while the worker is running, there is no deadlock.
- **Cancel:** `Worker::cancel()` sets an `std::atomic<bool>`; the progress
  lambda returns `false` on the next callback and the core unwinds its cleanup
  path.
- **Closing the window** while busy cancels the worker and waits up to 5 s
  before letting the application exit.

The model itself is a plain `QAbstractTableModel` over `std::vector<freerar::Entry>`
with a `QSortFilterProxyModel` using `Qt::UserRole` sort keys (case-folded name,
numeric size, numeric mtime, entry kind, mode). Sorting never mutates the source
vector, so selection → core pattern mapping is stable.

---

## Cross-platform notes

| Concern | Handling |
|---|---|
| Text locale | CLI and GUI call `std::setlocale(LC_ALL, "")` before anything else; libarchive needs the locale to convert member names. |
| Wide paths on Windows | `archive_read_open_filename_w` / `archive_write_open_filename_w` under `_WIN32`. |
| Permissions on Windows | Only the read-only attribute is mapped; `std::filesystem::permissions` with `replace`. |
| Qt build | Makefile locates `moc` via `qmake6 -query QT_HOST_LIBEXECS`, falling back to `moc` (override with `make MOC=…`). CMake uses `AUTOMOC`. |
| MSVC | CMake adds `/utf-8`; Make path is for GCC/Clang (MSYS2, BSD, Linux, macOS). |
| Executable name | GNU Make writes `build/freerar`; on Windows/MSYS2 the toolchain appends `.exe`. |

---

## Testing

- `tests/run_tests.sh` — 91 assertions: round-trip for 7 formats (create,
  list, test, extract, byte compare, symlink, empty folder, Unicode name),
  format inference, compression levels, excludes, dereference, include
  filters, overwrite policies, traversal attacks (built with Python `tarfile`),
  corruption detection, help/version/exit codes.
- Run with `make test` or `FREERAR=/path/to/freerar tests/run_tests.sh`.
- `tests/gui_smoke.cpp` — compiled manually (see BUILDING.md) and run with
  `QT_QPA_PLATFORM=offscreen` to exercise archive loading, model population and
  both dialogs without a display server; can save PNG screenshots.
- CI: `.github/workflows/ci.yml` builds and tests on Ubuntu, FreeBSD (VM
  action) and Windows MSYS2 UCRT64.

---

## Extending FreeRAR

**Adding a writable format**

1. Add the enumerator to `freerar::Format` in `src/core/freerar.h`.
2. Add `format_name`, `format_description`, `parse_format`,
   `format_from_extension` entries and `all_formats()` in `src/core/freerar.cpp`.
3. Add the `switch` case in `create()` setting the libarchive format/filter and
   options.
4. Add the extension to `extension_for_format` / `kKnownSuffixes` in
   `src/gui/dialogs.cpp` and the file filters in `main_window.cpp`.
5. Update `docs/FORMATS.md`, `docs/CLI.md`, the man page and the test suite’s
   `FORMATS` list.

**Adding a CLI option** — parse it in the relevant `cmd_*` function, map it to
an `Options` field, document it in `CLI.md`, `freerar.1` and `--help`.

**Localisation** — user-visible GUI strings are plain `QStringLiteral`s today.
Converting them to `tr()` and shipping `.ts` files would be a welcome,
self-contained contribution.
