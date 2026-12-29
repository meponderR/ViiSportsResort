use anyhow::{bail, Context, Result};
use std::ffi::{OsStr, OsString};
use std::io::{BufRead, BufReader, Read};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Arc};
use std::time::{Duration, Instant};
use sysinfo::{ProcessRefreshKind, ProcessesToUpdate, System};

pub type Log<'a> = &'a dyn Fn(&str);

#[derive(Clone, Default)]
pub struct Cancel(Arc<AtomicBool>);

/// The error of a cancelled job, so the window can tell it from a failure.
#[derive(Debug)]
pub struct Cancelled;
impl std::fmt::Display for Cancelled {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        f.write_str("Cancelled")
    }
}
impl std::error::Error for Cancelled {}

impl Cancel {
    pub fn cancel(&self) {
        self.0.store(true, Ordering::SeqCst);
    }
    pub fn check(&self) -> Result<()> {
        if self.0.load(Ordering::SeqCst) {
            bail!(Cancelled);
        }
        Ok(())
    }
}

/// A command that opens no console window.
pub fn command(program: impl AsRef<OsStr>) -> Command {
    #[allow(unused_mut)]
    let mut command = Command::new(program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
    command
}

/// Runs a program, passing every output line to `log`, and returns its exit code. Cancelling ends the program and
/// the processes it started.
pub fn run(program: &Path, args: &[OsString], folder: &Path, path_prefix: &[PathBuf], log: Log, cancel: &Cancel) -> Result<i32> {
    let mut command = command(program);
    command.args(args).current_dir(folder).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    if !path_prefix.is_empty() {
        let old = std::env::var_os("PATH").unwrap_or_default();
        let all = path_prefix.iter().cloned().chain(std::env::split_paths(&old));
        command.env("PATH", std::env::join_paths(all)?);
    }
    #[cfg(unix)]
    std::os::unix::process::CommandExt::process_group(&mut command, 0);

    let mut child = command.spawn().with_context(|| format!("{} could not be started", program.display()))?;
    let (send, lines) = mpsc::channel();
    forward(child.stdout.take().unwrap(), send.clone());
    forward(child.stderr.take().unwrap(), send);

    let mut code = None;
    let mut give_up = None;
    loop {
        match lines.recv_timeout(Duration::from_millis(100)) {
            Ok(line) => log(&line),
            Err(mpsc::RecvTimeoutError::Timeout) => {}
            Err(mpsc::RecvTimeoutError::Disconnected) => break,
        }
        if cancel.check().is_err() {
            kill_tree(&mut child);
            bail!(Cancelled);
        }
        if code.is_none() {
            code = child.try_wait()?;
            // Something the program left running may hold its output open: do not wait for that.
            give_up = code.map(|_| Instant::now() + Duration::from_secs(5));
        }
        if give_up.is_some_and(|t| Instant::now() > t) {
            break;
        }
    }
    let status = loop {
        if let Some(status) = code { break status }
        if cancel.check().is_err() {
            kill_tree(&mut child);
            bail!(Cancelled);
        }
        code = child.try_wait()?;
        std::thread::sleep(Duration::from_millis(20));
    };
    Ok(status.code().unwrap_or(-1))
}

fn forward(from: impl Read + Send + 'static, to: mpsc::Sender<String>) {
    std::thread::spawn(move || {
        let mut reader = BufReader::new(from);
        let mut line = Vec::new();
        while matches!(reader.read_until(b'\n', &mut line), Ok(n) if n > 0) {
            let text = String::from_utf8_lossy(&line);
            if to.send(plain(text.trim_end_matches(['\r', '\n']))).is_err() {
                return;
            }
            line.clear();
        }
    });
}

/// Without terminal colour codes.
fn plain(line: &str) -> String {
    let mut out = String::with_capacity(line.len());
    let mut chars = line.chars();
    while let Some(c) = chars.next() {
        if c != '\u{1b}' {
            out.push(c);
        } else if chars.next() == Some('[') {
            chars.by_ref().find(|c| ('@'..='~').contains(c));
        }
    }
    out
}

pub fn kill_tree(child: &mut Child) {
    #[cfg(windows)]
    let _ = command("taskkill").args(["/T", "/F", "/PID", &child.id().to_string()])
        .stdout(Stdio::null()).stderr(Stdio::null()).status();
    #[cfg(unix)]
    let _ = command("kill").args(["-KILL", "--", &format!("-{}", child.id())]).stderr(Stdio::null()).status();
    let _ = child.kill();
    let _ = child.wait();
}

pub fn find_on_path(name: &str) -> Option<PathBuf> {
    let file = format!("{name}{}", std::env::consts::EXE_SUFFIX);
    let path = std::env::var_os("PATH").unwrap_or_default();
    let mut folders: Vec<PathBuf> = std::env::split_paths(&path).collect();
    if cfg!(target_os = "macos") {
        // An app started from Finder does not get the shell's PATH.
        folders.extend(["/opt/homebrew/bin", "/usr/local/bin"].map(PathBuf::from));
    }
    // The Store's python.exe alias is an empty file that only opens the Store.
    folders.iter().map(|d| d.join(&file)).find(|p| p.metadata().is_ok_and(|m| m.is_file() && m.len() > 0))
}

// Linux cuts process names to 15 characters, which is just "ViiSportsResort".
fn is_game(process: &sysinfo::Process) -> bool {
    process.name().to_string_lossy().trim_end_matches(".exe") == "ViiSportsResort"
}

fn processes() -> System {
    let mut system = System::new();
    system.refresh_processes_specifics(ProcessesToUpdate::All, true, ProcessRefreshKind::nothing());
    system
}

pub fn game_running() -> bool {
    processes().processes().values().any(is_game)
}

/// Ends a running game and waits until it is gone, because its files cannot be replaced before that.
pub fn stop_game() -> Result<()> {
    for _ in 0..50 {
        let system = processes();
        let games: Vec<_> = system.processes().values().filter(|p| is_game(p)).collect();
        if games.is_empty() {
            return Ok(());
        }
        for game in games {
            game.kill();
        }
        std::thread::sleep(Duration::from_millis(100));
    }
    bail!("ViiSports is still running and could not be closed.")
}
