// frar — FreeRAR command line interface
// SPDX-License-Identifier: GPL-3.0-or-later

use std::io::{IsTerminal, Write};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use clap::{Args, CommandFactory, Parser, Subcommand};
use freerar_core::entry::{format_time, mode_string};
use freerar_core::format::{human_size, FormatId};
use freerar_core::options::{
    CreateOptions, ExtractOptions, OverwritePolicy, WriteCrypto,
};
use freerar_core::progress::{CancelToken, OpContext, Progress};
use freerar_core::secret::SecretString;
use freerar_core::{ops, ErrorCode, FreerarError};

static INTERRUPTED: AtomicBool = AtomicBool::new(false);

#[derive(Parser)]
#[command(
    name = "frar",
    version,
    about = "FreeRAR — friendly archive tool",
    long_about = "Create, list, test, extract and convert archives. Encrypted ZIP/JAR (AES-256, ZipCrypto) supported."
)]
struct Cli {
    /// Suppress progress output
    #[arg(short = 'q', long = "quiet", global = true)]
    quiet: bool,
    /// Extra detail on stderr
    #[arg(short = 'v', long = "verbose", global = true)]
    verbose: bool,
    #[command(subcommand)]
    cmd: Cmd,
}

#[derive(Subcommand)]
enum Cmd {
    /// Create an archive
    #[command(name = "create", visible_alias = "c")]
    Create(CreateArgs),
    /// Add files or folders to an existing archive (rewrites the archive)
    Add(AddArgs),
    /// Delete entries from an existing archive (rewrites the archive)
    #[command(name = "delete", visible_alias = "rm", alias = "del", alias = "remove")]
    Delete(DeleteArgs),
    /// Extract entries (optionally filtered by patterns)
    #[command(name = "extract", visible_alias = "x", alias = "e")]
    Extract(ExtractArgs),
    /// List archive contents
    #[command(name = "list", visible_alias = "l")]
    List(ListArgs),
    /// Test archive integrity
    #[command(name = "test", visible_alias = "t")]
    Test(TestArgs),
    /// Show archive information
    #[command(name = "info", visible_alias = "i")]
    Info(InfoArgs),
    /// Convert an archive to another format
    Convert(ConvertArgs),
    /// Show supported formats and capabilities
    Formats(FormatsArgs),
    /// Print the SHA-256 hash of a file
    Hash { file: PathBuf },
    /// Verify files against a .sha256 checksum file (or an archive's .sha256 sidecar)
    Verify { file: String },
    /// Generate shell completions
    Completion { shell: clap_complete::Shell },
}

#[derive(Args, Clone)]
struct PasswordArgs {
    /// Prompt for a password (no echo)
    #[arg(short = 'p')]
    prompt: bool,
    /// Password on the command line (visible in process list)
    #[arg(long = "password")]
    password: Option<String>,
    /// Read the password from the first line of a file
    #[arg(long = "password-file")]
    password_file: Option<PathBuf>,
}

impl PasswordArgs {
    fn resolve(&self, what: &str) -> Result<Option<String>, FreerarError> {
        if self.prompt {
            let pw = rpassword::prompt_password(format!("{what} password: "))
                .map_err(|e| FreerarError::usage(format!("cannot read password: {e}")))?;
            return Ok(Some(pw));
        }
        if let Some(p) = &self.password {
            return Ok(Some(p.clone()));
        }
        if let Some(f) = &self.password_file {
            let text = std::fs::read_to_string(f)
                .map_err(|e| FreerarError::usage(format!("cannot read password file {}: {e}", f.display())))?;
            let line = text.lines().next().unwrap_or("").trim_end_matches('\r').to_owned();
            return Ok(Some(line));
        }
        Ok(None)
    }
}

#[derive(Args)]
struct CreateArgs {
    archive: String,
    #[arg(required = true)]
    inputs: Vec<String>,
    /// Output format (default: inferred from archive extension, else 7z)
    #[arg(short = 'f', long = "format")]
    format: Option<String>,
    /// Compression level 0..9 (also accepts -0 .. -9)
    #[arg(short = 'l', long = "level", default_value_t = 5)]
    level: i32,
    /// Skip matching paths (glob; repeatable)
    #[arg(long = "exclude")]
    exclude: Vec<String>,
    /// Follow symlinks when adding
    #[arg(short = 'L', long = "dereference")]
    dereference: bool,
    #[command(flatten)]
    pw: PasswordArgs,
    /// Use legacy ZipCrypto instead of AES-256 (weaker)
    #[arg(long = "zipcrypto")]
    zipcrypto: bool,
}

#[derive(Args)]
struct AddArgs {
    archive: String,
    #[arg(required = true)]
    inputs: Vec<String>,
    #[command(flatten)]
    pw: PasswordArgs,
}

#[derive(Args)]
struct DeleteArgs {
    archive: String,
    #[arg(required = true)]
    patterns: Vec<String>,
    #[command(flatten)]
    pw: PasswordArgs,
}

#[derive(Args)]
struct ExtractArgs {
    archive: String,
    patterns: Vec<String>,
    /// Destination directory
    #[arg(short = 'C', long = "directory", alias = "output")]
    directory: Option<PathBuf>,
    /// Conflict policy: ask, overwrite, skip, rename
    #[arg(short = 'o', long = "overwrite", default_value = "ask")]
    overwrite: String,
    #[arg(long = "no-symlinks")]
    no_symlinks: bool,
    #[arg(long = "no-permissions")]
    no_permissions: bool,
    #[arg(long = "no-times")]
    no_times: bool,
    #[command(flatten)]
    pw: PasswordArgs,
    /// Safe extraction: maximum number of entries
    #[arg(long = "max-entries")]
    max_entries: Option<String>,
    /// Safe extraction: maximum total uncompressed size (e.g. 2G)
    #[arg(long = "max-total-size")]
    max_total_size: Option<String>,
    /// Safe extraction: maximum size of one entry (e.g. 500M)
    #[arg(long = "max-file-size")]
    max_file_size: Option<String>,
}

#[derive(Args)]
struct ListArgs {
    archive: String,
    /// Names only
    #[arg(short = 's', long = "short")]
    short: bool,
    /// Machine-readable JSON output
    #[arg(long = "json")]
    json: bool,
}

#[derive(Args)]
struct TestArgs {
    archive: String,
    #[command(flatten)]
    pw: PasswordArgs,
}

#[derive(Args)]
struct InfoArgs {
    archive: String,
    #[arg(long = "json")]
    json: bool,
}

#[derive(Args)]
struct ConvertArgs {
    source: String,
    destination: String,
    #[arg(short = 'f', long = "format")]
    format: Option<String>,
    #[arg(short = 'l', long = "level", default_value_t = 5)]
    level: i32,
    #[arg(long = "exclude")]
    exclude: Vec<String>,
    #[command(flatten)]
    pw: PasswordArgs,
    #[arg(long = "new-password")]
    new_password: Option<String>,
    #[arg(long = "new-password-file")]
    new_password_file: Option<PathBuf>,
    #[arg(long = "zipcrypto")]
    zipcrypto: bool,
}

#[derive(Args)]
struct FormatsArgs {
    #[arg(long = "json")]
    json: bool,
}

fn parse_size(text: &str) -> Result<u64, String> {
    let s = text.trim();
    let idx = s.find(|c: char| !c.is_ascii_digit()).unwrap_or(s.len());
    if idx == 0 {
        return Err(format!("invalid size: {text}"));
    }
    let value: u64 = s[..idx].parse().map_err(|_| format!("invalid size: {text}"))?;
    let suffix = s[idx..].to_ascii_lowercase();
    let mult: u64 = match suffix.as_str() {
        "" | "b" => 1,
        "k" | "kb" | "kib" => 1024,
        "m" | "mb" | "mib" => 1024 * 1024,
        "g" | "gb" | "gib" => 1024 * 1024 * 1024,
        "t" | "tb" | "tib" => 1024u64.pow(4),
        _ => return Err(format!("invalid size suffix: {text}")),
    };
    value.checked_mul(mult).ok_or_else(|| format!("size too large: {text}"))
}

fn parse_overwrite(s: &str) -> Result<OverwritePolicy, String> {
    match s.to_ascii_lowercase().as_str() {
        "ask" => Ok(OverwritePolicy::Ask),
        "overwrite" | "yes" => Ok(OverwritePolicy::Overwrite),
        "skip" | "no" => Ok(OverwritePolicy::Skip),
        "rename" => Ok(OverwritePolicy::Rename),
        _ => Err(format!("unknown overwrite mode '{s}' (ask, overwrite, skip, rename)")),
    }
}

struct Printer {
    quiet: bool,
    verbose: bool,
    tty: bool,
    state: Mutex<PrinterState>,
}

struct PrinterState {
    last: Instant,
    drawn: bool,
}

impl Printer {
    fn new(quiet: bool, verbose: bool) -> Arc<Self> {
        Arc::new(Self {
            quiet,
            verbose,
            tty: std::io::stderr().is_terminal(),
            state: Mutex::new(PrinterState { last: Instant::now() - Duration::from_secs(2), drawn: false }),
        })
    }
    fn on_progress(&self, p: &Progress) {
        if self.quiet {
            return;
        }
        let Ok(mut st) = self.state.lock() else { return };
        let now = Instant::now();
        if now.duration_since(st.last) < Duration::from_millis(80) && p.entry_index != p.entry_count {
            return;
        }
        st.last = now;
        if self.tty {
            let pct = if p.bytes_total > 0 {
                ((p.bytes_done.min(p.bytes_total) * 100) / p.bytes_total) as u32
            } else if p.entry_count > 0 {
                ((p.entry_index.min(p.entry_count) * 100) / p.entry_count) as u32
            } else {
                0
            };
            let name: String = {
                let chars: Vec<char> = p.current.chars().collect();
                if chars.len() > 44 {
                    format!("...{}", chars[chars.len() - 41..].iter().collect::<String>())
                } else {
                    p.current.clone()
                }
            };
            eprint!("\r\x1b[K[{:3}%] {}", pct, name);
            let _ = std::io::stderr().flush();
            st.drawn = true;
        } else if self.verbose {
            eprintln!("  {}", p.current);
        }
    }
    fn finish(&self) {
        if let Ok(mut st) = self.state.lock() {
            if st.drawn {
                eprint!("\r\x1b[K");
                let _ = std::io::stderr().flush();
                st.drawn = false;
            }
        }
    }
}

fn make_ctx(quiet: bool, verbose: bool) -> (OpContext, Arc<Printer>) {
    let printer = Printer::new(quiet, verbose);
    let cancel = CancelToken::new();
    let printer_clone = printer.clone();
    let cancel_clone = cancel.clone();
    let progress = Box::new(move |p: &Progress| {
        printer_clone.on_progress(p);
        if INTERRUPTED.load(Ordering::Relaxed) {
            cancel_clone.cancel();
        }
    });
    (OpContext { cancel, progress: Some(progress), ask_overwrite: None }, printer)
}

fn format_error(e: &FreerarError) -> i32 {
    eprintln!("frar: {}", e.message);
    e.code.as_i32()
}

fn run(cli: Cli) -> i32 {
    let _ = ctrlc::set_handler(|| {
        INTERRUPTED.store(true, Ordering::Relaxed);
    });
    let quiet = cli.quiet;
    let verbose = cli.verbose;
    match cli.cmd {
        Cmd::Create(a) => {
            let format = match &a.format {
                Some(f) => match FormatId::parse(f) {
                    Some(f) => f,
                    None => {
                        eprintln!("frar: unknown format '{f}' (see 'frar formats')");
                        return ErrorCode::Usage.as_i32();
                    }
                },
                None => FormatId::from_extension(&a.archive).unwrap_or_else(|| {
                    eprintln!("frar: warning: unknown archive extension, using 7z (pass -f to choose)");
                    FormatId::SevenZip
                }),
            };
            let password = match a.pw.resolve("Archive") {
                Ok(p) => p,
                Err(e) => return format_error(&e),
            };
            let has_pw = password.as_deref().map(|p| !p.is_empty()).unwrap_or(false);
            if has_pw && !format.can_encrypt() {
                eprintln!("frar: encryption is only supported for ZIP and JAR archives (AES-256 or ZipCrypto)");
                return ErrorCode::Unsupported.as_i32();
            }
            let opts = CreateOptions {
                format,
                level: a.level.clamp(0, 9),
                follow_symlinks: a.dereference,
                excludes: a.exclude,
                password: password.map(SecretString::from),
                crypto: if a.zipcrypto { WriteCrypto::ZipCrypto } else { WriteCrypto::None },
            };
            let (ctx, printer) = make_ctx(quiet, verbose);
            let r = ops::create(&a.archive, &a.inputs, &opts, &ctx);
            printer.finish();
            match r {
                Ok(info) => {
                    let enc = if has_pw {
                        if a.zipcrypto { ", encrypted (ZipCrypto)" } else { ", encrypted (AES-256)" }
                    } else {
                        ""
                    };
                    println!(
                        "Created {}  ({}{}, {} entries, {})",
                        a.archive,
                        format.description(),
                        enc,
                        info.entries,
                        human_size(info.bytes)
                    );
                    0
                }
                Err(e) => format_error(&e),
            }
        }
        Cmd::Add(a) => {
            let password = match a.pw.resolve("Archive") {
                Ok(p) => p,
                Err(e) => return format_error(&e),
            };
            let (ctx, printer) = make_ctx(quiet, verbose);
            let r = ops::add_to_archive(&a.archive, &a.inputs, password.as_deref(), &ctx);
            printer.finish();
            match r {
                Ok(info) => {
                    println!("Added to {}  ({} entries total, {})", a.archive, info.entries, human_size(info.bytes));
                    0
                }
                Err(e) => format_error(&e),
            }
        }
        Cmd::Delete(a) => {
            let password = match a.pw.resolve("Archive") {
                Ok(p) => p,
                Err(e) => return format_error(&e),
            };
            let (ctx, printer) = make_ctx(quiet, verbose);
            let r = ops::delete_from_archive(&a.archive, &a.patterns, password.as_deref(), &ctx);
            printer.finish();
            match r {
                Ok(info) => {
                    println!("Deleted {} entries from {}  ({} entries remain, {})", info.skipped, a.archive, info.entries, human_size(info.bytes));
                    0
                }
                Err(e) => format_error(&e),
            }
        }
        Cmd::Extract(a) => {
            let overwrite = match parse_overwrite(&a.overwrite) {
                Ok(o) => o,
                Err(e) => {
                    eprintln!("frar: {e}");
                    return ErrorCode::Usage.as_i32();
                }
            };
            let password = match a.pw.resolve("Archive") {
                Ok(p) => p,
                Err(e) => return format_error(&e),
            };
            let mut limits = freerar_core::options::Limits::default();
            if let Some(v) = &a.max_entries {
                match parse_size(v) {
                    Ok(n) => limits.max_entries = n,
                    Err(e) => { eprintln!("frar: {e}"); return ErrorCode::Usage.as_i32(); }
                }
            }
            if let Some(v) = &a.max_total_size {
                match parse_size(v) {
                    Ok(n) => limits.max_total_bytes = n,
                    Err(e) => { eprintln!("frar: {e}"); return ErrorCode::Usage.as_i32(); }
                }
            }
            if let Some(v) = &a.max_file_size {
                match parse_size(v) {
                    Ok(n) => limits.max_file_bytes = n,
                    Err(e) => { eprintln!("frar: {e}"); return ErrorCode::Usage.as_i32(); }
                }
            }
            let opts = ExtractOptions {
                destination: a.directory.clone().unwrap_or_else(|| PathBuf::from(".")),
                overwrite,
                include_patterns: a.patterns,
                preserve_permissions: !a.no_permissions,
                preserve_mtime: !a.no_times,
                no_symlinks: a.no_symlinks,
                password: password.map(SecretString::from),
                limits,
            };
            let interactive = overwrite == OverwritePolicy::Ask && std::io::stdin().is_terminal();
            let always = Arc::new(std::sync::atomic::AtomicU8::new(0)); // 0 = ask, 1 = overwrite all
            let mut ctx = make_ctx(quiet, verbose).0;
            let printer = Printer::new(quiet, verbose);
            let printer_clone = printer.clone();
            let cancel = ctx.cancel.clone();
            ctx.progress = {
                let printer_inner = printer.clone();
                let cancel_clone = ctx.cancel.clone();
                let cancel2 = cancel.clone();
                let _ = printer_clone;
                let _ = cancel_clone;
                Some(Box::new(move |p: &Progress| {
                    printer_inner.on_progress(p);
                    if INTERRUPTED.load(Ordering::Relaxed) {
                        cancel2.cancel();
                    }
                }))
            };
            if interactive {
                let always_shared = always.clone();
                ctx.ask_overwrite = Some(Box::new(move |path: &str, size: u64| {
                    if always_shared.load(Ordering::Relaxed) == 1 {
                        return OverwritePolicy::Overwrite;
                    }
                    eprint!("\nReplace {} ({})?\n  [y]es, [n]o, [a]ll, [r]ename: ", path, human_size(size));
                    let _ = std::io::stderr().flush();
                    let mut line = String::new();
                    if std::io::stdin().read_line(&mut line).is_err() {
                        return OverwritePolicy::Skip;
                    }
                    match line.trim().chars().next().map(|c| c.to_ascii_lowercase()) {
                        Some('y') => OverwritePolicy::Overwrite,
                        Some('a') => {
                            always_shared.store(1, Ordering::Relaxed);
                            OverwritePolicy::Overwrite
                        }
                        Some('r') => OverwritePolicy::Rename,
                        _ => OverwritePolicy::Skip,
                    }
                }));
            }
            let dest_before = opts.destination.clone();
            let r = ops::extract(&a.archive, &opts, &ctx);
            printer.finish();
            match r {
                Ok(info) => {
                    if info.cancelled {
                        eprintln!("frar: Cancelled");
                        return ErrorCode::General.as_i32();
                    }
                    print!(
                        "Extracted {} entries ({}) to {}",
                        info.entries,
                        human_size(info.bytes),
                        dest_before.display()
                    );
                    if info.skipped > 0 {
                        print!(", {} skipped", info.skipped);
                    }
                    println!();
                    0
                }
                Err(e) => format_error(&e),
            }
        }
        Cmd::List(a) => {
            let ctx = OpContext::default();
            let r = ops::list(&a.archive, &ctx);
            if !r.ok {
                eprintln!("frar: {}", r.error);
                return if r.code == 0 { 1 } else { r.code };
            }
            if a.json {
                let v = serde_json::json!({
                    "archive": a.archive,
                    "entries": r.entries.iter().map(|e| serde_json::json!({
                        "path": e.path, "size": e.size, "mtime": e.mtime,
                        "mode": mode_string(e.mode), "is_dir": e.is_dir,
                        "is_symlink": e.is_symlink, "is_encrypted": e.is_encrypted,
                        "symlink": e.symlink,
                    })).collect::<Vec<_>>(),
                    "total_size": r.total_size,
                    "entry_count": r.entries.len(),
                });
                println!("{}", v);
                return 0;
            }
            if a.short {
                for e in &r.entries {
                    println!("{}", e.path);
                }
                return 0;
            }
            println!("{:>10}  {:<16}  {:<10}  {}", "Size", "Modified", "Mode", "Name");
            println!("{:>10}  {:<16}  {:<10}  {}", "----------", "----------------", "----------", "----");
            for e in &r.entries {
                let size = if e.is_dir { String::new() } else { human_size(e.size.max(0) as u64) };
                let mut name = e.path.clone();
                if e.is_dir && !name.ends_with('/') {
                    name.push('/');
                }
                if e.is_encrypted {
                    name.push_str("  [encrypted]");
                }
                println!("{:>10}  {:<16}  {:<10}  {}", size, format_time(e.mtime), mode_string(e.mode), name);
            }
            println!("\n{} entries, {} uncompressed", r.entries.len(), human_size(r.total_size));
            0
        }
        Cmd::Test(a) => {
            let password = match a.pw.resolve("Archive") {
                Ok(p) => p,
                Err(e) => return format_error(&e),
            };
            let (ctx, printer) = make_ctx(quiet, verbose);
            let r = ops::test(&a.archive, password.as_deref(), &ctx);
            printer.finish();
            match r {
                Ok(info) => {
                    if info.cancelled {
                        eprintln!("frar: Cancelled");
                        return ErrorCode::General.as_i32();
                    }
                    println!("OK — {} passed: {} entries, {} checked", a.archive, info.entries, human_size(info.bytes));
                    0
                }
                Err(e) => {
                    eprintln!("frar: {}: FAILED — {}", a.archive, e.message);
                    e.code.as_i32()
                }
            }
        }
        Cmd::Info(a) => {
            let ctx = OpContext::default();
            let r = ops::list(&a.archive, &ctx);
            if !r.ok {
                eprintln!("frar: {}", r.error);
                return if r.code == 0 { 1 } else { r.code };
            }
            let files = r.entries.iter().filter(|e| !e.is_dir && !e.is_symlink).count();
            let dirs = r.entries.iter().filter(|e| e.is_dir).count();
            let links = r.entries.iter().filter(|e| e.is_symlink).count();
            let enc = r.entries.iter().filter(|e| e.is_encrypted).count();
            let archive_size = std::fs::metadata(&a.archive).map(|m| m.len()).unwrap_or(0);
            let known = FormatId::from_extension(&a.archive);
            if a.json {
                let v = serde_json::json!({
                    "archive": a.archive,
                    "format": known.map(|f| f.as_str()),
                    "entries": r.entries.len(), "files": files, "folders": dirs,
                    "symlinks": links, "encrypted_entries": enc,
                    "uncompressed_size": r.total_size, "archive_size": archive_size,
                });
                println!("{}", v);
                return 0;
            }
            println!("Archive:      {}", a.archive);
            println!(
                "Format:       {}",
                known.map(|f| f.description().to_owned()).unwrap_or_else(|| "auto-detected by libarchive".into())
            );
            println!("Entries:      {} ({} files, {} folders, {} symlinks)", r.entries.len(), files, dirs, links);
            if enc > 0 {
                println!("Encrypted:    {enc} entries (ZIP/JAR: AES or ZipCrypto supported; other formats: extract with 7z/unrar)");
            }
            println!("Uncompressed: {}", human_size(r.total_size));
            println!("Archive size: {}", human_size(archive_size));
            if r.total_size > 0 && archive_size > 0 {
                println!("Ratio:        {:.1}%", 100.0 * r.total_size as f64 / archive_size as f64);
            }
            0
        }
        Cmd::Convert(a) => {
            let format = match &a.format {
                Some(f) => match FormatId::parse(f) {
                    Some(f) => f,
                    None => {
                        eprintln!("frar: unknown format '{f}' (see 'frar formats')");
                        return ErrorCode::Usage.as_i32();
                    }
                },
                None => FormatId::from_extension(&a.destination).unwrap_or_else(|| {
                    eprintln!("frar: warning: unknown destination extension, using 7z (pass -f to choose)");
                    FormatId::SevenZip
                }),
            };
            let src_pw = match a.pw.resolve("Source") {
                Ok(p) => p,
                Err(e) => return format_error(&e),
            };
            let new_pw = if let Some(p) = &a.new_password {
                Some(p.clone())
            } else if let Some(f) = &a.new_password_file {
                match std::fs::read_to_string(f) {
                    Ok(t) => Some(t.lines().next().unwrap_or("").trim_end_matches('\r').to_owned()),
                    Err(e) => {
                        eprintln!("frar: cannot read password file {}: {e}", f.display());
                        return ErrorCode::Usage.as_i32();
                    }
                }
            } else {
                None
            };
            let has_new = new_pw.as_deref().map(|p| !p.is_empty()).unwrap_or(false);
            if has_new && !format.can_encrypt() {
                eprintln!("frar: output encryption is only supported for ZIP and JAR archives");
                return ErrorCode::Unsupported.as_i32();
            }
            let create_opts = CreateOptions {
                format,
                level: a.level.clamp(0, 9),
                follow_symlinks: false,
                excludes: a.exclude,
                password: new_pw.map(SecretString::from),
                crypto: if a.zipcrypto { WriteCrypto::ZipCrypto } else { WriteCrypto::None },
            };
            let extract_opts = ExtractOptions {
                password: src_pw.map(SecretString::from),
                ..Default::default()
            };
            let (ctx, printer) = make_ctx(quiet, verbose);
            let r = ops::convert(&a.source, &a.destination, &create_opts, &extract_opts, &ctx);
            printer.finish();
            match r {
                Ok(info) => {
                    println!(
                        "Converted {} -> {}  ({}, {} entries, {})",
                        a.source, a.destination, format.description(), info.entries, human_size(info.bytes)
                    );
                    0
                }
                Err(e) => format_error(&e),
            }
        }
        Cmd::Formats(a) => {
            let caps = freerar_core::format_capabilities();
            if a.json {
                let v = serde_json::json!({
                    "formats": caps.iter().map(|c| serde_json::json!({
                        "id": c.name, "extensions": c.extension, "description": c.description,
                        "create": true, "encrypt": c.encrypt, "single_file": c.single_file,
                        "capabilities": c.capabilities,
                    })).collect::<Vec<_>>(),
                    "read_only": ["rar","rar5","cab","lha","lzh","iso","cpio","ar/deb","rpm",
                                  "lzma","lzip","compress","docx","xlsx","pptx","odt","ods","odp",
                                  "epub","apk","war","warc","mtree"],
                });
                println!("{}", v);
                return 0;
            }
            println!("{:<8} {:<12} {:<6} {:<8} {:<6} {}", "ID", "Extension", "Create", "Encrypt", "Single", "Description");
            println!(
                "{:<8} {:<12} {:<6} {:<8} {:<6} {}",
                "--------", "------------", "------", "--------", "------", "--------------------------------"
            );
            for c in &caps {
                println!(
                    "{:<8} {:<12} {:<6} {:<8} {:<6} {}",
                    c.name,
                    c.extension,
                    "yes",
                    if c.encrypt { "yes" } else { "no" },
                    if c.single_file { "yes" } else { "no" },
                    c.description
                );
            }
            println!("\nEncryption: AES-256 (AE-2) and ZipCrypto are supported for ZIP and JAR archives.");
            println!("Reading additionally supports: rar, rar5, cab, lha/lzh, iso, cpio, ar/deb, rpm,");
            println!("lzma, lzip, compress (.Z), docx/xlsx/pptx/odt/ods/odp/epub/apk/war (ZIP-based),");
            println!("warc, mtree and any other format the linked libarchive reads.");
            0
        }
        Cmd::Hash { file } => match ops::sha256_file(&file.to_string_lossy()) {
            Ok(h) => {
                println!("{h}  {}", file.display());
                0
            }
            Err(e) => format_error(&e),
        },
        Cmd::Verify { file } => cmd_verify(&file),
        Cmd::Completion { shell } => {
            let mut cmd = Cli::command();
            let mut out = std::io::stdout();
            clap_complete::generate(shell, &mut cmd, "frar", &mut out);
            0
        }
    }
}

fn is_hex64(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|b| b.is_ascii_hexdigit())
}

fn parse_sha256_line(line: &str) -> Option<(String, String)> {
    // BSD style: SHA256 (name) = hash
    if let Some(rest) = line.strip_prefix("SHA256 (") {
        if let Some(idx) = rest.rfind(") = ") {
            let name = &rest[..idx];
            let hash = rest[idx + 4..].trim();
            if is_hex64(hash) {
                return Some((hash.to_ascii_lowercase(), name.to_string()));
            }
        }
    }
    // GNU sha256sum style: "<hash>  <name>" or "<hash> *<name>"
    if line.len() >= 66 {
        let hash = &line[..64];
        let sep = line.as_bytes()[64];
        if is_hex64(hash) && (sep == b' ' || sep == b'\t') {
            let rest = line[65..].trim_start_matches([' ', '\t']);
            let name = rest.strip_prefix('*').unwrap_or(rest);
            if !name.is_empty() {
                return Some((hash.to_ascii_lowercase(), name.to_string()));
            }
        }
    }
    // Bare hash line: target is derived from the .sha256 file name.
    if is_hex64(line) {
        return Some((line.to_ascii_lowercase(), String::new()));
    }
    None
}

fn cmd_verify(file: &str) -> i32 {
    let path = std::path::Path::new(file);
    if !path.is_file() {
        eprintln!("frar: file not found: {file}");
        return 1;
    }
    let checksum_path: std::path::PathBuf = if file.to_ascii_lowercase().ends_with(".sha256") {
        path.to_path_buf()
    } else {
        let sidecar = std::path::PathBuf::from(format!("{file}.sha256"));
        if sidecar.is_file() {
            sidecar
        } else {
            eprintln!("frar: no checksum file found for {file} (expected {file}.sha256)");
            return 1;
        }
    };
    let text = match std::fs::read_to_string(&checksum_path) {
        Ok(t) => t,
        Err(e) => {
            eprintln!("frar: cannot read {}: {e}", checksum_path.display());
            return 1;
        }
    };
    let base_dir = checksum_path.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or_else(|| std::path::Path::new("."));
    let mut checked = 0usize;
    let mut failed = 0usize;
    let mut saw_line = false;
    for raw in text.lines() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        saw_line = true;
        let Some((expected, mut name)) = parse_sha256_line(line) else {
            eprintln!("frar: {}: cannot parse checksum line", checksum_path.display());
            failed += 1;
            continue;
        };
        if name.is_empty() {
            let fname = checksum_path.file_name().and_then(|s| s.to_str()).unwrap_or("");
            let base = fname.strip_suffix(".sha256").or_else(|| fname.strip_suffix(".SHA256")).unwrap_or(fname);
            name = base.to_string();
        }
        let target = if std::path::Path::new(&name).is_absolute() {
            std::path::PathBuf::from(&name)
        } else {
            base_dir.join(&name)
        };
        if !target.is_file() {
            eprintln!("{name}: FAILED open or read (missing {})", target.display());
            failed += 1;
            continue;
        }
        match freerar_core::ops::sha256_file(&target.to_string_lossy()) {
            Ok(actual) => {
                if actual.eq_ignore_ascii_case(&expected) {
                    println!("{name}: OK");
                    checked += 1;
                } else {
                    println!("{name}: FAILED");
                    println!("  expected {expected}");
                    println!("  got      {actual}");
                    failed += 1;
                }
            }
            Err(e) => {
                eprintln!("frar: {name}: {}", e.message);
                failed += 1;
            }
        }
    }
    if !saw_line {
        eprintln!("frar: no checksum lines in {}", checksum_path.display());
        return 1;
    }
    if failed > 0 {
        eprintln!("frar: {failed} checksum(s) FAILED");
        1
    } else {
        println!("OK — {checked} file(s) verified against {}", checksum_path.display());
        0
    }
}

fn main() -> std::process::ExitCode {
    freerar_core::init_locale();
    // Behave like standard Unix tools when stdout is closed early (e.g. `frar l big | head`).
    #[cfg(unix)]
    unsafe {
        libc::signal(libc::SIGPIPE, libc::SIG_DFL);
    }
    // Pre-process "-0" .. "-9" into "--level=N" so both styles work.
    let raw: Vec<String> = std::env::args().collect();
    let args: Vec<String> = raw
        .into_iter()
        .enumerate()
        .map(|(i, a)| {
            if i > 0 && a.len() == 2 && a.starts_with('-') && a.as_bytes()[1].is_ascii_digit() {
                format!("--level={}", &a[1..])
            } else {
                a
            }
        })
        .collect();
    let cli = match Cli::try_parse_from(args) {
        Ok(c) => c,
        Err(e) => {
            let code = if e.use_stderr() {
                let _ = e.print();
                ErrorCode::Usage.as_i32()
            } else {
                let _ = e.print();
                0
            };
            return std::process::ExitCode::from(code as u8);
        }
    };
    let code = run(cli);
    std::process::ExitCode::from(code as u8)
}
