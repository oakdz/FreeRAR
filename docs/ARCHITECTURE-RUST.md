# FreeRAR — Initial Architecture Specification (Rust core + Qt 6/QML GUI)

Status: **Approved and implemented in 0.1.0.** See `README.md`, `docs/ROADMAP.md`
and `CHANGELOG.md` for what shipped; the C++ prototype moved to `legacy-cpp/`
and remains as a behavioural reference and test oracle.

**Implementation notes / deviations from the first draft**

- The CLI binary is `frar` (crate `freerar-cli`), the GUI binary is
  `freerar-gui`; the desktop/application name is FreeRAR.
- `crates/freerar-core/src/libarchive.rs` contains hand-written `extern "C"`
  bindings (no bindgen); all other Rust modules are safe Rust (tiny `unsafe`
  only for `localtime_r`/`mktime`/`setlocale`).
- `zip_native.rs` uses RustCrypto crates (`aes`, `hmac`, `sha1`, `sha2`,
  `pbkdf2`, `crc32fast`, `rand`) with `flate2` for deflate; no OpenSSL.
- `gui/` is QML (`Main.qml`, dialogs, components) over a thin C++ bridge
  (`core_bridge`, `archive_controller`, `entries_model`, `theme`).
- Core modules implemented: `error`, `format`, `entry`, `options`, `progress`,
  `secret`, `security`, `zip_native`, `libarchive`, `ops`; the task queue is
  currently "one task at a time" in the GUI and the CLI is synchronous with a
  cancel token — the multi-job `task` module is planned (see ROADMAP).
- ZIP crypto is verified both ways against `tests/zip_crypto_ref.py`
  (independent Python AES-256 AE-2 / ZipCrypto reference) and Python `zipfile`.
- Tests: Rust unit tests + 91-assertion legacy CLI suite (reused as oracle) +
  195-assertion extended CLI suite + offscreen QML smoke/screenshot harness.

---

## 1. Goals and constraints

| Priority | Requirement |
|---|---|
| P0 | One shared core (`freerar-core`) used by **both** the CLI and the GUI. No second implementation of extraction, path safety, or format logic. |
| P0 | Memory safety: safe Rust by default, `unsafe` denied except in audited FFI/backend modules with documented safety contracts. |
| P0 | Secure extraction: no path traversal, no symlink escape, configurable limits, atomic outputs. |
| P0 | Portability: Windows (MSVC), Linux (glibc/musl), macOS, FreeBSD/OpenBSD/NetBSD. |
| P1 | Truthful format capability system: reading, extraction, creation, update, encryption, testing and multi-volume are separate capability flags, never a single "supported" checkmark. |
| P1 | Structured errors (stable CLI exit codes) and structured diagnostics (`tracing`). |
| P1 | Consistent progress, cancellation and overwrite-prompt API across GUI and CLI. |
| P1 | Do not reimplement compression codecs. Wrap zlib, liblzma, zstd, bzip2, libarchive (or crates built on them). |
| P2 | Extensible backend registry; dynamic plugins only after the core API is stable. |
| Non-goal (v0.1) | Archive repair, RAR creation, multi-volume writing, plugin marketplace, cloud integration. |

**Rust toolchain note.** `rustc`/`cargo` are not installed in the current development
environment (only gcc/g++, Python 3.14, Qt 6.12 and libarchive 3.8 are present).
Implementation begins with installing a stable toolchain (rustup) or approving a
different split (see §12, Trade-off T1).

---

## 2. Proposed repository structure

```text
FreeRAR/
├── Cargo.toml                     # [workspace] members + shared lints/profile
├── rust-toolchain.toml            # pinned stable channel
├── crates/
│   ├── freerar-core/              # the brain: no Qt, no clap, no globals
│   │   ├── Cargo.toml
│   │   └── src/
│   │       ├── lib.rs             # re-exports + operation dispatch
│   │       ├── error.rs           # FreerarError, ErrorCode (exit codes)
│   │       ├── format.rs          # FormatId, FormatCapabilities, registry
│   │       ├── entry.rs           # EntryMeta, EntryKind, EntryId
│   │       ├── options.rs         # CreateOptions, ExtractOptions, Policy…
│   │       ├── request.rs         # Operation enum (single input for CLI/FFI)
│   │       ├── progress.rs        # Progress, CancelToken, OpContext
│   │       ├── security/
│   │       │   ├── mod.rs
│   │       │   ├── path.rs        # sanitize_entry_path, windows rules
│   │       │   ├── links.rs       # symlink/hardlink containment
│   │       │   └── limits.rs      # bomb / size / count / depth policy
│   │       ├── engines/
│   │       │   ├── mod.rs         # Backend trait, BackendRegistry
│   │       │   ├── libarchive.rs  # FFI wrapper: broad read + tar/7z/cpio/iso/ar write
│   │       │   ├── fr_native.rs   # native .fr archive: FR-LZ / FR-X range-coded LZ compression
│   │       │   ├── xar_native.rs  # native XAR reader/writer (independent of libarchive version)
│   │       │   ├── zip_native.rs  # ZIP/ZIP64/JAR + AES-256/192/128 + ZipCrypto
│   │       │   └── sniff.rs       # magic detection, confidence
│   │       ├── ops/
│   │       │   ├── list.rs
│   │       │   ├── extract.rs
│   │       │   ├── create.rs
│   │       │   ├── test.rs
│   │       │   ├── read_entry.rs
│   │       │   ├── convert.rs
│   │       │   ├── hash.rs
│   │       │   └── batch.rs
│   │       ├── task/
│   │       │   ├── mod.rs         # TaskManager, Job, JobState, logs
│   │       │   └── queue.rs       # bounded concurrency, priorities
│   │       ├── config.rs          # TOML config + profiles (no GUI types)
│   │       ├── secret.rs          # SecretString wrapper, zeroize, redaction
│   │       └── hash.rs            # SHA-256/512, BLAKE2/3, CRC32(C)
│   ├── freerar-ffi/               # C ABI consumed by Qt (cdylib + staticlib)
│   │   ├── Cargo.toml
│   │   ├── include/freerar_ffi.h  # hand-maintained C header
│   │   └── src/lib.rs             # opaque handles, JSON in/out, callbacks
│   ├── freerar-cli/               # crate freerar-cli, binary: `frar` (short, fast to type)
│   │   ├── Cargo.toml
│   │   └── src/{main.rs,args.rs,output.rs,progress.rs,completions.rs}
│   └── freerar-testkit/           # dev-only: fixture builders, ref. AES/ZipCrypto
├── gui/                           # Qt 6 / QML desktop app (CMake)
│   ├── CMakeLists.txt
│   ├── src/
│   │   ├── main.cpp               # QGuiApplication + QQmlApplicationEngine
│   │   ├── core_bridge.{h,cpp}    # owns FrEngine*, wraps FFI, threads
│   │   ├── archive_controller.{h,cpp}  # QObject exposed to QML
│   │   ├── entries_model.{h,cpp}  # QAbstractListModel (folders/search)
│   │   ├── tasks_model.{h,cpp}    # Task Manager list model
│   │   ├── preview_provider.{h,cpp} # QQuickImageProvider + text/hex
│   │   └── theme.{h,cpp}          # Theme singleton (Light/Dark/System/Glass)
│   └── qml/
│       ├── Main.qml
│       ├── Sidebar.qml
│       ├── ArchiveView.qml        # table/grid, breadcrumb, search
│       ├── PreviewPanel.qml
│       ├── TaskManager.qml
│       ├── dialogs/{Create,Extract,Settings,Password,Overwrite,Convert}.qml
│       └── components/{GlassCard,PillButton,GlassBackground,Toast}.qml
├── docs/
│   ├── adr/0001-workspace-layout.md … (decision records)
│   └── …
├── tests/                         # workspace-level integration + fixtures
├── fuzz/                          # cargo-fuzz targets
├── packaging/{windows,linux,bsd,macos}
└── .github/workflows/             # CI matrix
```

**Dependency direction (strict):**

```
freerar-cli ──► freerar-core ◄── freerar-ffi ◄── gui (C++/QML, links cdylib)
freerar-testkit ──► freerar-core (dev only)
```

No crate depends on Qt. `freerar-core` never reads environment variables for
behaviour except through explicit `Config` passed in.

---

## 3. Rust workspace design

- **Edition 2021**, stable channel pinned in `rust-toolchain.toml`.
- **Lints (workspace-wide):** `unsafe_code = "forbid"` at workspace level; the two
  FFI crates opt in with `#[allow(unsafe_code)]` only on annotated modules and
  `#![deny(unsafe_op_in_unsafe_fn)]`.
- **Dependency policy:** prefer `std`; curated crates only:
  `libc` / `libarchive-sys`-style binding, `flate2` (miniz_oxide or zlib feature),
  `aes`, `ctr`, `hmac`, `sha1`, `sha2`, `pbkdf2`, `crc32fast`, `rand` (getrandom),
  `zeroize` + `secrecy`, `thiserror`, `serde` + `serde_json` + `toml`,
  `tracing` + `tracing-subscriber`, `clap` + `clap_complete`, `rpassword`,
  `tempfile`, `rayon` (CPU-bound compression threads), `ctrlc` (CLI only),
  `blake3`/`blake2` optional. Everything else needs justification in an ADR.
- **Async:** core operations are **blocking** and cancellation-aware; async is not
  required inside the core. The task queue uses a bounded thread pool (+ `rayon`
  for parallel compression where a backend supports it). This keeps the CLI simple
  and avoids `tokio` overhead. (Revisit if a network backend is ever added.)
- **Feature flags:** `libarchive` (default), `zip-native` (default), `hash-extra`,
  `ffi` (cdylib build). `freerar-ffi` enables `ffi`; CLI does not.
- **Build profiles:** `release` with `lto = "thin"`, `codegen-units = 1`,
  `strip = "debuginfo"`, `panic = "unwind"` (FFI boundary catches unwinds).
- **MSRV:** current stable − 2 releases; documented in README.

### Core module responsibilities

| Module | Responsibility | Explicitly not responsible for |
|---|---|---|
| `error` | `FreerarError { code: ErrorCode, message, context: Vec<Context>, source }`; maps to exit codes 0–6 | UI strings |
| `format` | `FormatId` enum, `FormatCapabilities`, static registry of descriptors (id, extensions, names, flags) | I/O |
| `engines::sniff` | Magic-byte + extension detection returning `Confidence` (Certain/Likely/Hint) | Opening data |
| `engines::*` | Implements `ReadBackend`/`WriteBackend`; owns all `unsafe` FFI | Path policy, limits, UI |
| `security::path` | `sanitize_entry_path(name) -> Option<SafeRelPath>`; Windows device names, ADS colons, trailing dots/spaces, `..`, drive/UNC/root stripping | Deciding conflicts |
| `security::links` | Symlink target containment, hardlink target validation | Creating entries |
| `security::limits` | `Limits { max_entries, max_total_bytes, max_file_bytes, max_depth, max_ratio }`, enforcement counters | User preference storage |
| `ops::*` | Orchestrate one operation using a backend + policy + progress + limits | Format-specific details |
| `task` | Job queue, concurrency cap, run/pause/cancel state, per-job log ring buffer | Qt models |
| `progress` | `Progress { entry_index, entry_count, bytes_done, bytes_total, current }`, `CancelToken` (`Arc<AtomicBool>`), `OpContext { progress callback, cancel token, ask_overwrite callback, limits }` | Platform UI |
| `secret` | Wraps passwords, zeroizes on drop, redacts from `Debug`/logs | Key management / keyfiles |
| `config` | TOML schema: settings, compression profiles, extraction defaults, security limits | QSettings / GUI widgets |
| `hash` | Streaming hash + verify against manifests | Archive logic |

---

## 4. Archive backend abstraction

Two concepts are kept separate: **format** (container: zip, 7z, tar, cpio, iso, xar, fr,
ar, raw+filter) and **codec** (deflate, lzma2, zstd, bzip2, lz4, stored).

### 4.1 Capabilities

```rust
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Support { Yes, No, ReadOnly, ExternalTool, Planned }

#[derive(Clone, Copy)]
pub struct FormatCapabilities {
    pub read: Support,
    pub extract: Support,
    pub create: Support,
    pub update: Support,          // in-place add/remove/rename; may be rewrite-based
    pub encrypt_read: Support,    // decrypt protected entries
    pub encrypt_write: Support,   // create protected archives
    pub test: Support,
    pub multi_volume_read: Support,
    pub multi_volume_write: Support,
    pub symlinks: Support,
    pub unix_perms: Support,
    pub timestamps: TimestampPrecision,
}

pub struct FormatDescriptor {
    pub id: FormatId,
    pub name: &'static str,            // "7z", "tar.zst", "jar"
    pub extensions: &'static [&'static str],
    pub description: &'static str,
    pub capabilities: FormatCapabilities,
    pub backend: BackendId,
}
```

`FormatCapabilities` is surfaced verbatim by `frar formats --json` and by the
GUI's format chooser, so the UI never offers an action the backend cannot honour
(e.g. the encryption fields are disabled for 7z/tar until a backend supports it).

### 4.2 Traits

```rust
pub trait ReadBackend: Send + Sync {
    fn id(&self) -> BackendId;
    fn capabilities(&self) -> &'static [FormatDescriptor];
    /// Cheap, read-only header sniff used for detection (first 64 KiB).
    fn sniff(&self, head: &[u8], filename: Option<&Path>) -> Confidence;
    fn open(&self, source: ArchiveSource, cred: Option<SecretString>)
        -> Result<Box<dyn ArchiveReader>, FreerarError>;
}

pub trait ArchiveReader: Send {
    fn format(&self) -> FormatId;
    fn entries(&mut self) -> Result<Vec<EntryMeta>, FreerarError>; // cached where possible
    fn read_entry(&mut self, id: &EntryId, sink: &mut dyn Write, ctx: &OpContext)
        -> Result<u64, FreerarError>;
    fn verify(&mut self, ctx: &OpContext) -> Result<VerifyReport, FreerarError>;
}

pub trait WriteBackend: Send + Sync {
    fn create(&self, sink: ArchiveSink, format: FormatId, opts: &WriteOptions,
              cred: Option<SecretString>) -> Result<Box<dyn ArchiveWriter>, FreerarError>;
}

pub trait ArchiveWriter: Send {
    fn add_entry(&mut self, meta: &EntryMeta, src: &mut dyn Read, ctx: &OpContext)
        -> Result<(), FreerarError>;
    fn finish(self: Box<Self>) -> Result<WriteReport, FreerarError>;
}
```

- `ArchiveSource` is either a seekable file handle or a streaming reader (raw
  single-file streams); `ArchiveSink` is a temp file path opened with exclusive
  create so the core controls atomic rename.
- `EntryId` is backend-defined (central-directory index for ZIP, entry offset for
  libarchive), opaque to callers.
- **Update** is a trait implemented via rewrite strategy (`extract-to-temp + rebuild`),
  with a documented warning that it is O(archive size). No backend claims true
  in-place update in v1.
- **Encryption** is expressed only through `Option<SecretString>` in open/create,
  never via algorithm-specific enum leakage into the UI; `WriteOptions` carries
  `crypto: Option<WriteCrypto>` (e.g. `Aes256`, `ZipCrypto`).

### 4.3 Backend implementations

| Backend | Responsibilities in v1 | Why |
|---|---|---|
| `LibarchiveBackend` | Read/extract/list/test for every container libarchive supports (7z, zip, rar/rar5, tar + gz/bz2/xz/zst/lz4, cpio, ar, iso, cab, lha, xar, rpm, raw single-file filters). Create: 7z, tar*, cpio, ar, iso, raw+filter, unencrypted ZIP/JAR. | Broadest format coverage with one audited C library; avoids inventing format code. |
| `FrNative` (`fr_native.rs`) | Native FreeRAR `.fr` container + compressor: 32-byte header, per-entry 256 KiB–16 MiB blocks, TOC with names/types/modes/mtimes/offsets/CRC32, and two methods: FR-LZ (LZ77 + per-block canonical Huffman, levels 1–4) and FR-X (range-coded adaptive LZ77 with 4–16 MiB window, rep distances, matched-literal contexts and 12-bit length tree, levels 5–9). Used by list/extract/test/preview/create. | First-class native format with no libarchive dependency; FR-X targets high compression on redundant data (logs, text, repeated chunks) while storing incompressible blocks raw. |
| `XarNative` (`xar_native.rs`) | Native XAR read/list/extract/test/preview/create (zlib TOC + heap, SHA-1 checksums, directories, symlinks, unicode names via base64). Used instead of libarchive because libarchive 3.7.x (Ubuntu 24.04 / Debian) misreads multi-file XAR entry sizes on extraction. | Small, fully specified container; removes the libarchive/libxml2 version dependency and keeps XAR working identically on every platform. |
| `ZipNativeBackend` | ZIP/ZIP64/JAR read+create incl. AES-128/192/256 (AE-1/AE-2), ZipCrypto, symlinks, Unix perms; store + deflate. | libarchive cannot decrypt or encrypt; this is a small, well-specified format we can own in safe Rust + RustCrypto. Port of the already cross-validated C++ engine (`tests/zip_crypto_ref.py` stays as independent oracle). |
| `ExternalToolBackend` (optional, off by default) | Delegates decryption of encrypted 7z/RAR to `7z`/`unrar` if present on PATH, with explicit user setting "Backends → external tools". | Honest fallback for formats we cannot decrypt in-process; never required. |
| Future | `SevenZipNativeBackend` (AES-7z), multi-volume split/join, WIM. | Only with a filled-in capability matrix and tests. |

Format detection order: (1) magic sniff via all read backends → `Certain`,
(2) extension hint, (3) libarchive guess. A file with a wrong extension is opened
by content; a `.gz` single-file stream is forced to raw decoding so text payloads
are not misdetected as mtree (mirrors a fixed bug in the C++ prototype).

---

## 5. Operations API (the single entry point)

Both CLI and FFI construct the same value and call the same function:

```rust
pub enum Operation {
    List   { archive: PathBuf, include: Vec<Pattern> },
    Extract{ archive: PathBuf, dest: PathBuf, policy: OverwritePolicy,
             include: Vec<Pattern>, limits: Limits, password: Option<SecretString>,
             preserve: PreserveFlags },
    Create { archive: PathBuf, inputs: Vec<PathBuf>, format: Option<FormatId>,
             level: CompressionLevel, codec: Option<CodecId>, excludes: Vec<Pattern>,
             follow_symlinks: bool, crypto: Option<WriteCrypto>, password: Option<SecretString> },
    Test   { archive: PathBuf, password: Option<SecretString> },
    ReadEntry { archive: PathBuf, entry: String, max_bytes: u64, password: Option<SecretString> },
    ExtractEntryTo { archive: PathBuf, entry: String, dest: PathBuf, password: Option<SecretString> },
    Convert { source: PathBuf, dest: PathBuf, create: CreateOptions, source_password: Option<SecretString> },
    Hash   { path: PathBuf, algos: Vec<HashAlgo> },
    Batch  { jobs: Vec<Operation> },
}

pub fn execute(op: Operation, ctx: &OpContext) -> Result<OperationResult, FreerarError>;
```

`OperationResult` is an enum containing typed data; `serde::Serialize` gives JSON for
the FFI and `--json` output for the CLI. The Task Manager simply calls `execute` on a
pool thread with its own `OpContext`.

**Cancellation:** `OpContext.cancel: CancelToken` is polled in every chunk loop and
inside libarchive callbacks; cancel unwinds, temp outputs are deleted, result is
`ErrorCode::Cancelled` (mapped to CLI exit code 1). **Overwrite prompt:**
`OpContext.ask_overwrite(entry, size) -> OverwritePolicy` synchronous callback; CLI
implements it with a terminal prompt, the GUI bridge with a blocking queued call to
the Qt GUI thread (same proven pattern as the current prototype).

---

## 6. GUI-to-core communication design

**Choice: in-process C ABI (`freerar-ffi`) called from a thin C++ layer; QML never
touches FFI directly.**

```
QML  ──signals/slots/properties──►  C++ controllers (ArchiveController, TasksModel, …)
                                         │  JSON request + callbacks
                                         ▼
                                   freerar-ffi  (C ABI, cdylib/staticlib)
                                         │  safe Rust
                                         ▼
                                   freerar-core
```

### 6.1 C ABI surface (stable, JSON-in/JSON-out)

```c
typedef struct FrEngine FrEngine;
typedef struct FrTask   FrTask;

typedef struct {
    uint64_t bytes_done, bytes_total;
    uint32_t entry_index, entry_count;
    const char* current_utf8;   /* valid only during callback */
} FrProgress;

typedef void (*FrProgressCb)(void* user, const FrProgress* p);
typedef void (*FrDoneCb)(void* user, int32_t code, const char* result_json, const char* error);
/* returns 0=overwrite 1=skip 2=rename; called from worker thread */
typedef int32_t (*FrAskOverwriteCb)(void* user, const char* path_utf8, uint64_t size);

FrEngine* fr_engine_new(void);
void      fr_engine_free(FrEngine*);
FrTask*   fr_task_start(FrEngine*, const char* request_json,
                        FrAskOverwriteCb ask, FrProgressCb prog, FrDoneCb done, void* user);
void      fr_task_cancel(FrTask*);
void      fr_task_free(FrTask*);
const char* fr_version(void);
const char* fr_formats_json(void);
const char* fr_capabilities_json(const char* format_id);
const char* fr_last_error(void);
```

- All entry points catch panics (`std::panic::catch_unwind`) and convert to
  `ErrorCode::Internal`; no unwinding crosses the FFI boundary.
- Strings cross as UTF-8 `char*`; results are owned by the task handle until
  `fr_task_free`.
- JSON request/response keeps the ABI forward-compatible without version bumps for
  option additions (schema version field `"v": 1`).
- Alternative considered: local JSON-RPC sidecar process (§12, T3).

### 6.2 Qt side

- `CoreBridge` (QObject, C++) owns the `FrEngine`, starts tasks, forwards callbacks to
  the GUI thread with a queued invocation, exposes `Q_PROPERTY`/`Q_INVOKABLE`.
- `ArchiveController` exposes to QML: `open(url)`, `entriesModel` (QAbstractListModel
  with folder-prefix + search filtering, synthetic folders for archives lacking dir
  entries), `breadcrumb`, `searchText`, `archiveInfo`, `extractSelected()`,
  `preview(entry)`.
- `TasksModel` (QAbstractListModel) surfaces the Task Manager: job name, kind,
  percent, bytes, current file, speed, elapsed/ETA, state, cancel button; per-job log
  text comes from `OperationResult`/task log events.
- Overwrite prompt: FFI calls `FrAskOverwriteCb` on the worker thread; the C++ bridge
  uses `QMetaObject::invokeMethod(..., Qt::BlockingQueuedConnection)` to show a QML
  dialog on the GUI thread and returns the chosen policy.
- **Preview without extracting** (QML): `ArchiveController.preview(entry)` calls
  `ReadEntry { max_bytes = 64 MiB }`; bytes go to `PreviewProvider`:
  - images (PNG/JPEG/WebP/GIF/BMP/ICO, SVG via `QtSvg`/`SVG Image` with no script
    execution) rendered as `QQuickImageProvider` pixmaps (size capped);
  - text-like (txt/md/json/xml/csv/code) decoded UTF-8 in a read-only `TextArea`
    (cap 2 MiB with truncation notice);
  - other binary → hex viewer (first 256 KiB) + metadata card;
  - PDF: optional Poppler-Qt6 page image provider if linked, otherwise metadata card
    with "Extract and open" action;
  - the preview panel always carries **Extract As…** and **Open with Default App**
    buttons (the latter extracts the single entry to a temp dir first).
  - Encrypted entries: controller prompts a `PasswordDialog`, retries up to 3 times,
    caches the password in memory only for that archive session.
- **Classic modern layout:** a `Theme` object drives a Light/Dark/System palette and
  flat classic styling for a 7-Zip/Ark-style window (menu bar, text toolbar,
  address bar, file table, status bar, built-in themed file manager). The earlier
  Liquid Glass experiment was removed in favour of this classic design.
  Qt Quick Controls use the Basic style with a thin customisation layer.
- **Tabs / multiple archives:** `ArchiveController` is instantiated per tab;
  `TabModel` owns them. Each keeps its own navigation, selection, search and cached
  password state.

---

## 7. CLI-to-core communication design

**Direct Rust dependency** (`freerar-cli` depends on `freerar-core`), no FFI, no
subprocess. `cli/main.rs` only parses arguments, builds `Operation`, chooses a
progress renderer and maps `ErrorCode` → process exit code.

- Parser: `clap` v4 derive; subcommands `create|c`, `extract|x`, `list|l`, `test|t`,
  `info|i`, `convert`, `formats`, `hash`, `batch`, `version`, `completion`.
- Output modes: human (tables), `--quiet` (result line only), `--verbose`,
  `--json` (machine-readable: list/info/formats/test/convert). JSON schema is
  versioned and documented in `docs/JSON-SCHEMA.md`.
- Progress: single status line on stderr when it is a TTY; `--progress=plain|none|json`
  for automation; SIGINT/SIGTERM installed via `ctrlc` → `CancelToken`.
- Passwords: `-p` uses `rpassword` (no echo) only when stdin is a TTY; `--password`
  (documented as process-list visible), `--password-file FILE`; never logged.
- Exit codes (stable): `0` ok, `1` general/I/O/cancelled, `2` usage, `3` unsupported
  format/method, `4` corrupt archive, `5` password required/wrong, `6` blocked by
  safety limit.
- Shell completions generated by `clap_complete` for bash/zsh/fish/PowerShell/elvish;
  man page generated from clap metadata + hand-written prose.
- `frar cli-show <args>`/GUI "Show CLI command" builds an equivalent argument
  vector from the same `Operation` (one shared formatter in core: `Operation::to_cli_args`).

---

## 8. Error-handling strategy

```rust
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum ErrorCode {
    Ok = 0, General = 1, Usage = 2, Unsupported = 3,
    Corrupt = 4, BadPassword = 5, Blocked = 6, Internal = 7,
}

#[derive(Debug, thiserror::Error)]
#[error("{message}")]
pub struct FreerarError {
    pub code: ErrorCode,
    pub message: String,
    pub path: Option<PathBuf>,
    pub entry: Option<String>,
    pub context: Vec<ErrorContext>,        // "while reading central directory"…
    #[source] pub source: Option<Box<dyn std::error::Error + Send + Sync>>,
}
```

- No panics in library code; `unwrap/expect` denied by clippy lint (`unwrap_used`,
  `expect_used`, `panic` in `freerar-core`), allowed only in tests.
- Errors are values; `?` with `From` conversions at backend boundaries. libarchive
  error strings are wrapped into `ErrorContext` and classified into `ErrorCode`.
- FFI catches unwinds; CLI maps `ErrorCode` to exit status; GUI shows `message` in a
  toast/dialog and logs `context` at debug level.
- Passwords never appear in `Debug`, `Display`, logs, JSON errors, or crash reports
  (`SecretString` with custom `Debug`; `zeroize` on drop; `tracing` field filter test).

---

## 9. Security architecture

**Threat model:** the archive is untrusted; the destination filesystem is trusted;
the user is trusted to choose destination and policies; other local processes are
not modelled (documented TOCTOU caveat).

1. **Path pipeline** (`security::path`): reject NUL; convert `\` → `/`; strip drive
   prefix `X:` and UNC/root; drop `.` and empty components; reject any `..`; reject
   `:` in components (ADS); on Windows reject reserved device names (`CON`, `PRN`,
   `AUX`, `NUL`, `COM1-9`, `LPT1-9`) with or without extension, trailing dots/spaces,
   and names > 255 UTF-16 units; result is a relative `SafeRelPath` that by
   construction cannot leave the destination.
2. **Symlinks:** created only when the target is relative and lexically contained in
   the destination; absolute targets and `..` escapes are skipped. Hardlink
   references use the same sanitizer and must already exist in the destination.
3. **Limits** (`security::limits`, defaults configurable, unlimited optional):
   max entries, max total uncompressed bytes, max single entry, max compression ratio
   (bomb heuristic, default 1000× with warning), max nesting depth for nested previews,
   free-space reserve check before extraction. Violations → `ErrorCode::Blocked`
   (exit 6), partial current file removed.
4. **Overwrite policy** is explicit: default `Ask`; non-interactive `Ask` degrades to
   `Skip`; `Overwrite` uses `remove_all` semantics that never follow symlinks; `Rename`
   picks first free `name (N).ext`.
5. **Atomic outputs:** creation writes `archive.part-<random>` in the destination
   directory and renames on success; failure/cancel deletes the temp file. Single-entry
   extracts go through a private temp directory and rename/copy.
6. **Crypto:** AES-CTR + HMAC-SHA1 + PBKDF2-HMAC-SHA1 (WinZip AE-2) with RustCrypto
   crates (constant-time tag/verifier comparison); `SecretString` zeroized; verify
   key derivation against published test vectors and the Python independent reference.
7. **Preview safety:** no embedded web engine, no script execution, SVG rendered by
   `QtSvg` (no scripting), image decode size caps, text/hex output only; never execute
   archive content. "Open with Default App" is always an explicit user action on an
   extracted temp file.
8. **Fuzzing & adversarial tests:** path sanitizer, ZIP parser, libarchive wrapper,
   pattern matcher; fixtures for zip-slip, symlink escapes, zip bombs, truncated
   headers, overlapping offsets, huge entry counts, malformed Unicode and mismatched
   sizes. Sanitizers (ASan/UBSan) on the C backend in CI.

---

## 10. Cross-platform compatibility strategy

| Platform | Target / toolchain | Notes |
|---|---|---|
| Linux | `x86_64-unknown-linux-gnu` + `musl`, `aarch64-unknown-linux-gnu` | glibc builds via distro packages; musl static CLI; Flatpak + AppImage for GUI |
| Windows | `x86_64-pc-windows-msvc` (primary), `aarch64-pc-windows-msvc` | `windeployqt`; context-menu shell extension optional (separate signed DLL, not in core) |
| macOS | `x86_64-apple-darwin`, `aarch64-apple-darwin` (universal binary) | `macdeployqt`, signing/notarization in release pipeline |
| BSD | FreeBSD tier-1 CI; OpenBSD/NetBSD/DragonFly best-effort builds, CLI-first | pkg-config for libarchive; docs never claim untested GUI parity |

- **System libraries:** libarchive (BSD-2), zlib, liblzma, zstd, bzip2 — resolved via
  `pkg-config`; a vendored build script (`libarchive-sys` with `bundled` feature) is
  the fallback for Windows/macOS where system libs are absent. RustCrypto removes the
  OpenSSL system dependency for ZIP encryption.
- **Paths:** `std::path::Path` + UTF-8 at archive/FFI boundaries; Windows wide-char
  APIs via `std::os::windows::ffi::OsStrExt` in the libarchive wrapper.
- **Locale:** Rust strings are UTF-8 by construction; libarchive charset conversion is
  configured explicitly (UTF-8) at the wrapper boundary instead of relying on
  `setlocale`.
- **Qt 6:** minimum 6.8 (CI tests on the current stable; 6.12.1 verified); QML
  modules required: `QtQuick`, `QtQuick.Controls`, `QtQuick.Layouts`.
  Dialogs open as separate OS windows via `popupType: Popup.Window` (Qt 6.8+).

---

## 11. Testing strategy

| Layer | Tooling | What it covers |
|---|---|---|
| Unit tests | `cargo test` per crate | path sanitizer table, pattern matcher, limits, date conversions, capability matrix, error→exit mapping |
| Crypto vectors | `cargo test` | RFC 6070 PBKDF2, FIPS-197 AES-256, HMAC-SHA1; independent Python oracle (`tests/zip_crypto_ref.py`) for AES-256 AE-2 & ZipCrypto read/write |
| Format fixtures | `freerar-testkit` + `tests/fixtures/` | valid/corrupt/encrypted/unusual archives for every format; round-trip create/list/test/extract for every writable format; ZIP64; unicode names; symlinks; empty dirs |
| Adversarial | `tests/security.rs` | zip-slip, absolute/UNC/drive paths, symlink escapes, hardlinks, ADS, reserved names, truncation, wrong password, bomb ratio, entry-count limits |
| Fuzzing | `cargo fuzz` (nightly) | `sanitize_entry_path`, ZIP central-directory parser, libarchive open/iterate harness |
| Compile-fail / lints | `cargo clippy -- -D warnings`, `cargo fmt --check`, `cargo deny` (licenses/advisories) | dependency & license policy |
| CLI contract | integration tests invoking the `frar` binary | exit codes 0–6, `--json` schema snapshots, quiet/verbose output, completions generation |
| GUI | Qt Quick Test + offscreen smoke scenario, optional Squish; `QT_QPA_PLATFORM=offscreen` screenshots | open archive, navigate folders, search, preview text/image, create/extract dialogs, settings, password prompt, cancel |
| Cross-platform CI | GitHub Actions: Ubuntu x86_64 (+ musl), Windows MSVC, macOS arm64/x86_64, FreeBSD VM | build, unit/integration, clippy; release artifacts unsigned until signing keys exist |
| Performance | `criterion` benchmarks | create/extract throughput for tar.zst, zip deflate, encrypted zip; regression gate ±10% |
| Memory safety | ASan/UBSan for C backend job; `cargo miri` on pure-Rust modules where feasible | FFI boundary and ZIP parser |

A fixture manifest records provenance and expected hashes for every archive; fixtures
generated by Python `tarfile`/`zipfile`/`cryptography` (never by FreeRAR itself) for
cross-implementation validation.

---

## 12. Trade-offs considered

| # | Decision | Alternatives | Why this choice | Cost / risk |
|---|---|---|---|---|
| T1 | **Greenfield Rust core replacing the existing C++ prototype** | Keep C++17 core (already passing 91 CLI assertions, libarchive + own AES ZIP engine) and add Rust CLI/QML on top via C ABI | Meets the stated requirement (Rust core, Rust CLI, one engine); memory safety; cleaner module boundaries; RustCrypto drops OpenSSL; the C++ core/tests become a reference oracle during the port | Requires rustc/cargo (not installed yet); rewrite effort; parity gate before switching GUI; keep C++ tree alive until parity |
| T2 | **libarchive FFI as primary backend** | Pure-Rust formats only (zip/tar) and skip breadth; or reimplement 7z/rar | No realistic way to reimplement 40+ formats; leverages mature C library; ZIP encryption handled natively where libarchive is lacking | `unsafe` FFI surface; must wrap carefully, fuzz, and isolate `unsafe` to one module; system dependency or vendored build |
| T3 | **In-process C ABI (JSON messages) between Qt and Rust** | Sidecar JSON-RPC process over stdio/socket; or cxx bridge with typed FFI | Lowest latency; direct progress/cancel callbacks; JSON payloads keep ABI stable without bindgen/cxx codegen; simplest packaging (single app) | Core panic or memory bug could take down GUI (mitigated by `catch_unwind` and safe Rust); two edges to keep schema-compatible |
| T4 | **QML + custom Qt Quick style for GUI** (replacing Qt Widgets prototype) | Keep Qt Widgets; Slint | Declarative layouts, animations, GPU-accelerated effects needed for Liquid Glass, better touch/high-DPI story; C++ bridge stays thin | More C++/QML integration code (models, providers); QML debugging; styling consistency requires a custom style discipline |
| T5 | **Blocking core operations on a task thread-pool; no async runtime in core** | tokio everywhere | Simpler cancellation/progress semantics; matches blocking C libraries and CPU-bound work; fewer dependencies | GUI/CLI must move work off UI thread (already the design); no async network backends if added later (can add then) |
| T6 | **RustCrypto for ZIP AES instead of OpenSSL** | OpenSSL EVP; ring | Pure Rust, no system SSL dependency on Windows/macOS, audited crates, constant-time primitives, enough performance for CTR/HMAC | AES-NI speed depends on `aes` crate runtime detection (acceptable; benchmark in CI) |
| T7 | **Compile-time backend registry; dynamic plugins deferred** | `libloading` plugin system in v1 | Avoids premature stable ABI; most formats already covered by libarchive + native ZIP; plugins can be added behind explicit manifest/permissions later | Third parties cannot add formats without recompiling in v1 |
| T8 | **Rewrite-based update/conversion (extract to temp + rebuild)** | Per-format in-place editors | Correct for all formats; no partial-write corruption; clear warning about archive-size cost | Slower and needs temp disk space (documented; free-space check) |
| T9 | **Keep the existing C++ prototype until Rust reaches parity** | Delete now and restart | The C++ engine has verified AES/ZipCrypto cross-checks and 91 CLI tests; it is the oracle for the port, not dead weight | Temporary duplication in repo; must label clearly (e.g. `legacy/` once Rust CLI exists) |

---

## 13. Delivery plan after approval

| Phase | Deliverable | Exit criterion |
|---|---|---|
| P0 | Rust toolchain + workspace skeleton (`core` types, error, formats, sniff, path/limits/links) with unit tests | `cargo test` green; path sanitizer equivalence table vs C++ tests |
| P1 | `LibarchiveBackend` read/list/extract/test + `ZipNativeBackend` read (AES/ZipCrypto) | Adversarial + encrypted fixtures pass; independent Python oracle validates |
| P2 | `WriteBackend` (7z, tar*, zip/java, cpio, ar, iso, xar, fr, raw+filter, encrypted ZIP/JAR) + `freerar-cli` parity | CLI contract tests (exit codes, `--json`, passwords, limits, convert) green |
| P3 | `freerar-ffi` C ABI + Qt/QML shell: archive view, breadcrumbs, search, preview panel, extract/create/settings/password dialogs, task manager, theme | Offscreen GUI smoke tests + screenshots on Linux; Windows/macOS CI builds |
| P4 | Hardening: fuzzing, benchmarks, batch, hashing, recent files, operation history, CLI completion/man pages, packaging | Security review checklist; releases for Linux/Windows/FreeBSD |

Open questions for the owner before P0 starts:

1. Approve Rust core + QML rebuild (with C++ prototype kept as oracle), or prefer a
   faster path that keeps the C++ core and adds Rust CLI + QML GUI over the C ABI?
2. Is installing a Rust stable toolchain in this environment acceptable?
3. Any hard constraint on binary size / static linking / Qt version baseline (6.5 vs
   6.8 LTS) for the first Rust-based release?
