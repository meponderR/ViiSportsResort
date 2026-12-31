//! Puts the finished game together. tools/build.ps1 and tools/build.sh do the same for a build from the command line: keep
//! them in step.
use crate::config::write_atomic;
use crate::native;
use crate::process::{kill_tree, stop_game, Cancel, Log};
use crate::workspace::slashes;
use crate::{launcher, Workspace};
use anyhow::{ensure, Context, Result};
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

/// Dawn is built with MSVC. Its runtime goes next to the game so the folder also works on a PC without it.
pub const MSVC_RUNTIME: [&str; 4] = ["msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll"];

pub fn system32() -> PathBuf {
    PathBuf::from(std::env::var_os("SystemRoot").unwrap_or_else(|| "C:\\Windows".into())).join("System32")
}

/// Every file below the folder.
pub fn files_in(folder: &Path) -> Result<Vec<PathBuf>> {
    let (mut files, mut folders) = (Vec::new(), vec![folder.to_owned()]);
    while let Some(next) = folders.pop() {
        for entry in fs::read_dir(&next).with_context(|| format!("{} could not be read", next.display()))? {
            let entry = entry?;
            if entry.file_type()?.is_dir() { folders.push(entry.path()) } else { files.push(entry.path()) }
        }
    }
    Ok(files)
}

fn copy_into(file: &Path, folder: &Path) -> Result<()> {
    fs::copy(file, folder.join(file.file_name().unwrap()))
        .with_context(|| format!("{} could not be copied to {}", file.display(), folder.display()))?;
    Ok(())
}

pub fn stage(ws: &Workspace, log: Log, cancel: &Cancel) -> Result<()> {
    log("Putting the game folder together...");
    stop_game()?;
    let (bin, out) = (ws.at(native::BUILD), ws.game_out());
    let callouts = out.join("UserData").join("vr_callouts");
    fs::create_dir_all(&callouts)?;
    for file in [native::GAME_EXE, "dsp_coef.bin", "initial_pipeline_cache.db"] {
        copy_into(&bin.join(file), &out)?;
    }
    // On Linux everything is in the program itself.
    if !native::LINUX {
        for entry in fs::read_dir(&bin)? {
            let path = entry?.path();
            if path.extension().is_some_and(|e| e.eq_ignore_ascii_case("dll")) {
                copy_into(&path, &out)?;
            }
        }
    }
    let bootstrap = bin.join("wii_bootstrap");
    for file in files_in(&bootstrap)? {
        let target = out.join("wii_bootstrap").join(file.strip_prefix(&bootstrap)?);
        fs::create_dir_all(target.parent().unwrap())?;
        fs::copy(&file, &target)?;
    }
    copy_into(&ws.at("src/runtime/assets/certs/cacert.pem"), &out)?;
    for file in files_in(&ws.at("src/runtime/assets/vr_callouts"))? {
        if file.extension().is_some_and(|e| e == "png") {
            copy_into(&file, &callouts)?;
        }
    }
    if !out.join("portable.txt").exists() {
        fs::write(out.join("portable.txt"), "")?;
    }
    if cfg!(windows) {
        for dll in MSVC_RUNTIME {
            let dll = system32().join(dll);
            if dll.is_file() { copy_into(&dll, &out)? }
        }
    }
    stage_disc(&ws.extracted(), &out.join("disc"), log, cancel)?;
    use_staged_disc(&ws.config_path(), &ws.extracted(), log)?;
    Ok(fs::write(out.join(launcher::VERSION_FILE), concat!(env!("CARGO_PKG_VERSION"), "\n"))?)
}

/// Hard links take no extra space and become real files when the folder is copied elsewhere. A drive that cannot
/// link (another volume, exFAT) gets copies.
fn stage_disc(disc: &Path, out: &Path, log: Log, cancel: &Cancel) -> Result<()> {
    let (mut linked, mut copied) = (0, 0);
    for file in files_in(disc)? {
        cancel.check()?;
        let target = out.join(file.strip_prefix(disc)?);
        let from = file.metadata()?;
        if let Ok(old) = target.metadata() {
            if old.len() == from.len() && old.modified()? == from.modified()? {
                continue;
            }
            fs::remove_file(&target)?;
        }
        fs::create_dir_all(target.parent().unwrap())?;
        if fs::hard_link(&file, &target).is_ok() {
            linked += 1;
        } else {
            fs::copy(&file, &target)?;
            // So the next build can tell that it is the same file.
            fs::File::options().write(true).open(&target)?.set_modified(from.modified()?)?;
            copied += 1;
        }
    }
    log(&format!("disc: {linked} linked, {copied} copied"));
    Ok(())
}

/// Older configurations name this checkout's build/extracted by its full path: use the disc folder instead.
pub fn use_staged_disc(config: &Path, extracted: &Path, log: Log) -> Result<()> {
    let Ok(text) = fs::read_to_string(config) else { return Ok(()) };
    let extracted = slashes(extracted).to_lowercase();
    let mut changed = false;
    let lines: Vec<String> = text.split('\n').map(|line| {
        let value = line.trim_start().strip_prefix("dvd_root").and_then(|r| r.trim_start().strip_prefix('=')).map(str::trim_start);
        if let Some(rest) = value {
            let quote = rest.chars().next().filter(|c| matches!(c, '"' | '\''));
            if let Some((path, after)) = quote.and_then(|q| rest[1..].split_once(q)) {
                if path.replace("\\\\", "/").replace('\\', "/").trim_end_matches('/').to_lowercase() == extracted {
                    changed = true;
                    return format!("{}\"../disc\"{after}", &line[..line.len() - rest.len()]);
                }
            }
        }
        line.to_owned()
    }).collect();
    if changed {
        write_atomic(config, lines.join("\n").as_bytes())?;
        log("Config.toml: dvd_root is now ../disc");
    }
    Ok(())
}

/// Starts the game, and fails if it does not stay open for ten seconds.
pub fn smoke_test(ws: &Workspace, log: Log, cancel: &Cancel) -> Result<()> {
    log("Smoke test: starting the game for 10 seconds...");
    let mut game = launcher::start_smoke_test(ws)?;
    let end = Instant::now() + Duration::from_secs(10);
    let mut exited = None;
    while exited.is_none() && Instant::now() < end && cancel.check().is_ok() {
        std::thread::sleep(Duration::from_millis(100));
        exited = game.try_wait()?;
    }
    if exited.is_none() {
        kill_tree(&mut game);
    }
    cancel.check()?;
    if let Some(path) = launcher::newest_log(ws) {
        log(&format!("ALIVE_AT_10S={} LOG={}", exited.is_none(), path.display()));
        let text = String::from_utf8_lossy(&fs::read(&path)?).into_owned();
        let lines: Vec<_> = text.lines().collect();
        lines[lines.len().saturating_sub(30)..].iter().for_each(|l| log(l));
    }
    ensure!(exited.is_none(), "The game closed during the smoke test.");
    Ok(())
}
