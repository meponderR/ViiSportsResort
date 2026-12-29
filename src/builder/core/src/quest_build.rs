//! Builds the Quest app from the user's disc with the kit that tools/quest_kit.py makes: everything but the game is
//! already compiled in it. Compiles the translated game, links it with the kit and puts it in the app.
use crate::pipeline::FONT_NAMES;
use crate::process::{Cancel, Log};
use crate::{apk, launcher, ndk, Workspace};
use anyhow::{ensure, Context, Result};
use sha2::{Digest, Sha256};
use std::fmt::Write;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

const KIT: &str = "tools/quest-kit";
const SCHEMA: u32 = 1;
const OUT: &str = "build/quest";
pub const NINJA_FILE: &str = "build/quest/build.ninja";
const VERSION_FILE: &str = "build/builder/quest-app-version.txt";
const LIBRARY: &str = "build/quest/libmain.so";

/// What clang of the NDK gives the linker for this system besides our own options.
const LINK: &str = "-EL --fix-cortex-a53-843419 -z now -z relro -z max-page-size=16384 --use-android-relr-tags \
    --pack-dyn-relocs=relr --hash-style=gnu --eh-frame-hdr -m aarch64linux -shared --strip-all -soname libmain.so";

/// kit.json
#[derive(serde::Deserialize)]
#[serde(rename_all = "camelCase")]
struct Kit {
    schema: u32,
    ndk: String,
    /// SHA-256 of the sources the kit was compiled from (tools/quest_kit.py
    /// `sources_hash()`). Kits made before sources hashing existed have no
    /// `sources` field at all, which deserializes to `None` here.
    sources: Option<String>,
    pch: String,
    /// Compile flags for the translated code, and for the files with the game's data.
    translated: Vec<String>,
    data: Vec<String>,
    link_options: Vec<String>,
    /// In order; {kit} is its folder and {game} the place for what is compiled here.
    link: Vec<String>,
}

fn kit_file(ws: &Workspace) -> PathBuf {
    ws.at(KIT).join("kit.json")
}

pub fn has_kit(ws: &Workspace) -> bool {
    kit_file(ws).is_file()
}

pub fn is_compiled(ws: &Workspace) -> bool {
    ws.at(LIBRARY).is_file()
}

impl Kit {
    fn read(ws: &Workspace) -> Result<Self> {
        let kit: Self = serde_json::from_slice(&fs::read(kit_file(ws))?).context("tools/quest-kit/kit.json is damaged")?;
        ensure!(kit.schema == SCHEMA && kit.ndk == ndk::VERSION, "The Quest files are from another version of the builder. Unpack the builder again.");
        // A stale kit still links and runs, it just may lack current runtime
        // code (e.g. netplay). Warn loudly but never fail the build on it:
        // the user can still ship, and the fix is a kit rebuild either way.
        if let Some(reason) = kit.stale_reason(ws) {
            eprintln!("warning: the Quest kit in tools/quest-kit may be stale: {reason}. Rebuild it with `python tools/quest_kit.py` so the Quest app gets the current sources.");
        }
        Ok(kit)
    }

    /// Why this kit may predate the current sources, when its own metadata says so. `None` means
    /// the recorded `sources` hash is present and (where it can be recomputed) current.
    fn stale_reason(&self, ws: &Workspace) -> Option<String> {
        let recorded = self.sources.as_deref().map(str::trim).filter(|hash| !hash.is_empty());
        let recorded = match recorded {
            Some(hash) => hash,
            None => {
                return Some("kit.json carries no `sources` hash: it was made before sources hashing (and before netplay), so the Quest app inside may not have working netplay".to_string());
            }
        };
        match current_sources_hash(ws) {
            Some(current) if current != recorded => Some(format!(
                "kit.json `sources` hash {recorded} does not match the current sources ({current}): the kit was compiled from older sources"
            )),
            _ => None,
        }
    }
}

/// Recomputes tools/quest_kit.py `sources_hash()`: SHA-256 over
/// `name\\0<sha256 of CRLF-normalised bytes>\\n` for every git-tracked or untracked,
/// non-ignored file under src/runtime, src/aurora-main and src/android, in sorted order.
/// Best-effort by design: `None` when there is no git checkout to hash (a released
/// builder kit has no `.git`) or git fails, so the stale-kit guard stays warning-only
/// and can never break a build.
fn current_sources_hash(ws: &Workspace) -> Option<String> {
    if !ws.root.join(".git").exists() {
        return None;
    }
    let output = Command::new("git")
        .args(["ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", "src/runtime", "src/aurora-main", "src/android"])
        .current_dir(&ws.root)
        .output()
        .ok()?;
    if !output.status.success() {
        return None;
    }
    let listing = String::from_utf8_lossy(&output.stdout);
    let mut names: Vec<&str> = listing.split('\0').filter(|name| !name.is_empty()).collect();
    names.sort_unstable();
    let mut total = Sha256::new();
    for name in names {
        let path = ws.at(name);
        if !path.is_file() {
            continue;
        }
        let data = match fs::read(&path) {
            Ok(data) => data,
            Err(_) => continue,
        };
        // quest_kit.py hashes each file with CRLF folded to LF, so produce the same bytes.
        let mut normalised = Vec::with_capacity(data.len());
        let mut at = 0;
        while at < data.len() {
            if data[at] == b'\r' && at + 1 < data.len() && data[at + 1] == b'\n' {
                at += 1;
                continue;
            }
            normalised.push(data[at]);
            at += 1;
        }
        total.update(format!("{name}\0{:x}\n", Sha256::digest(&normalised)));
    }
    Some(format!("{:x}", total.finalize()))
}

/// The generated files to compile: those in some of the translator's lists, which have full paths, named from the root.
fn game_sources(ws: &Workspace, lists: &[&str]) -> Result<Vec<String>> {
    let list = fs::read_to_string(ws.at("build/generated/build_shards/shards.cmake"))?;
    let mut sources = Vec::new();
    let mut wanted = false;
    for line in list.lines() {
        if let Some(name) = line.strip_prefix("set(") {
            wanted = lists.contains(&name.trim());
        }
        let line = line.trim().trim_matches('"');
        if wanted && line.ends_with(".cpp") {
            let at = line.rfind("/build_shards/").with_context(|| format!("Unexpected line in shards.cmake: {line}"))?;
            sources.push(format!("build/generated{}", &line[at..]));
        }
    }
    ensure!(!sources.is_empty(), "The translator made no code to compile.");
    Ok(sources)
}

/// The assembly file that holds the disc's data is written for Windows. Only the names of the sections differ.
fn elf_data(ws: &Workspace) -> Result<String> {
    let text = fs::read_to_string(ws.at("build/generated/data_sections_init_blobs.S"))?;
    let elf = text.replace(".section .rdata,\"dr\"", ".section .rodata,\"a\",@progbits");
    Ok(if elf == text { elf } else { elf + "\n.section .note.GNU-stack,\"\",@progbits\n" })
}

/// Keeps the time of a file that would not change, so that it is not compiled again.
fn write_changed(file: &Path, text: &str) -> Result<()> {
    if fs::read_to_string(file).is_ok_and(|old| old == text) {
        return Ok(());
    }
    fs::create_dir_all(file.parent().unwrap())?;
    Ok(fs::write(file, text)?)
}

/// Writes the build file for Ninja, which runs in the root folder. All paths are relative, so spaces in the path of
/// that folder do no harm. Ninja skips what is up to date, so a stopped build goes on where it was.
pub fn prepare(ws: &Workspace, jobs: usize) -> Result<()> {
    let kit = Kit::read(ws)?;
    write_changed(&ws.at(OUT).join("data_blobs.S"), &elf_data(ws)?)?;

    let target = format!("--no-default-config --target=aarch64-none-linux-android29 --sysroot={}/sysroot", ndk::FOLDER);
    let mut text = format!("ninja_required_version = 1.10\nbuilddir = {OUT}\npool game\n  depth = {jobs}\n\n");
    for (rule, options) in [
        ("header", "$flags -x c++-header $in -o $out"),
        ("translated", &*format!("$flags -Xclang -include-pch -Xclang {OUT}/game.pch -c $in -o $out")),
        ("data", "$flags -c $in -o $out"),
    ] {
        writeln!(text, "rule {rule}\n  command = clang++ {target} -MMD -MF $out.d {options}\n  depfile = $out.d\n  deps = gcc\n  pool = game\n  description = Compiling $in\n")?;
    }
    // With the ending: Windows takes ".lld" for one.
    let linker = format!("ld.lld{}", std::env::consts::EXE_SUFFIX);
    writeln!(text, "rule link\n  command = {linker} @$out.rsp -o $out\n  rspfile = $out.rsp\n  rspfile_content = $line\n  description = Linking $out\n")?;

    let translated = kit.translated.join(" ");
    let data = kit.data.join(" ");
    writeln!(text, "build {OUT}/game.pch: header {}\n  flags = {translated}", kit.pch)?;
    let mut compile = |rule: &str, source: &str, flags: &str, needs: &str| {
        let object = format!("{OUT}/o/{}.o", source.rsplit('/').next().unwrap());
        writeln!(text, "build {object}: {rule} {source}{needs}\n  flags = {flags}").map(|_| object)
    };
    let needs = format!(" | {OUT}/game.pch");
    let mut functions = Vec::new();
    for source in game_sources(ws, &["MKW_BASE_COMMON_SHARDS"])? {
        functions.push(compile("translated", &source, &translated, &needs)?);
    }
    let mut objects = Vec::new();
    for source in game_sources(ws, &["MKW_BASE_REGISTRATION_SOURCES", "MKW_BASE_PORTABLE_SENSITIVE_SHARDS"])? {
        objects.push(compile("translated", &source, &translated, &needs)?);
    }
    objects.push(compile("data", "build/generated/data_sections_init.cpp", &data, "")?);
    objects.push(compile("data", "build/generated/guest_symbol_table.cpp", &data, "")?);
    let blobs = format!("{OUT}/data_blobs.S");
    let plain: Vec<_> = kit.data.iter().filter(|f| !f.starts_with("-std=")).map(String::as_str).collect();
    // The assembly file only names the .bin files.
    let bins = game_data(ws)?.iter().map(|f| format!(" {f}")).collect::<String>();
    objects.push(compile("data", &blobs, &plain.join(" "), &format!(" |{bins}"))?);

    let folder = ndk::FOLDER;
    let (libraries, runtime) = (format!("{folder}/{}", ndk::LIBRARIES), format!("{folder}/{}", ndk::RUNTIME));
    let builtins = format!("{runtime}/libclang_rt.builtins-aarch64-android.a");
    let ours: Vec<_> = kit.link.iter().map(|l| l.replace("{kit}", KIT)).collect();
    // The functions as in a library, which is what the desktop build makes of them. The others register themselves, so
    // nothing names them.
    let game = format!("{} --start-lib {} --end-lib", objects.join(" "), functions.join(" "));
    let line = [
        &format!("--sysroot={folder}/sysroot {LINK} {}", kit.link_options.join(" ")),
        &format!("{libraries}/crtbegin_so.o -L{runtime}/aarch64 -L{libraries} -L{folder}/sysroot/usr/lib/aarch64-linux-android"),
        &ours.join(" ").replace("{game}", &game),
        &format!("-lc++ -lm {builtins} -l:libunwind.a -ldl -lc {builtins} -l:libunwind.a -ldl {libraries}/crtend_so.o"),
    ].map(String::as_str).join(" ");
    let inputs: Vec<_> = ours.iter().filter(|l| l.starts_with(KIT)).map(String::as_str).collect();
    writeln!(text, "build {LIBRARY}: link {} {} | {}\n  line = {line}\ndefault {LIBRARY}", objects.join(" "), functions.join(" "), inputs.join(" "))?;
    write_changed(&ws.at(NINJA_FILE), &text)
}

fn game_data(ws: &Workspace) -> Result<Vec<String>> {
    let folder = "build/generated/data_sections_init_blobs";
    let mut files: Vec<_> = fs::read_dir(ws.at(folder))?.flatten().map(|f| format!("{folder}/{}", f.file_name().to_string_lossy())).collect();
    files.sort();
    Ok(files)
}

/// The version the finished app was made with, if it is not this builder's.
pub fn other_version(ws: &Workspace) -> Option<String> {
    launcher::noted_version(ws, ws.quest_app().is_file(), &ws.at(VERSION_FILE))
}

/// Puts the game and the user's fonts in the app and signs it.
pub fn package(ws: &Workspace, log: Log, cancel: &Cancel) -> Result<()> {
    cancel.check()?;
    let library = ws.at(LIBRARY);
    let fonts = FONT_NAMES.map(|f| (format!("assets/runtime_resources/{f}"), ws.game_out().join(f)));
    let mut added = vec![("lib/arm64-v8a/libmain.so", library.as_path())];
    added.extend(fonts.iter().map(|(name, file)| (name.as_str(), file.as_path())));
    let key = apk::key_file()?;
    log(&format!("Signing with {}", key.display()));
    let out = ws.quest_app();
    apk::make(&ws.at(KIT).join("ViiSportsQuest.apk"), &added, &out, &apk::Key::load_or_make(&key)?)?;
    fs::write(ws.at(VERSION_FILE), env!("CARGO_PKG_VERSION"))?;
    log(&format!("{} ({} MB). It contains the game: do not share it.", out.display(), out.metadata()?.len() / 1_000_000));
    Ok(())
}
