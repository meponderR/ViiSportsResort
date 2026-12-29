use crate::mii_db::MiiDatabase;
use crate::native;
use crate::pipeline::{missing_fonts, FONT_NAMES};
use crate::process::{command, find_on_path};
use crate::Workspace;
use anyhow::{Context, Result};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};

/// In the game folder: the version it was built from.
pub const VERSION_FILE: &str = "game-version.txt";

/// What starts the game where it is not a program of this system.
pub fn wine() -> Option<PathBuf> {
    std::env::var_os("VIISPORTS_WINE").map(PathBuf::from).or_else(|| find_on_path("wine"))
}

pub fn can_start_games() -> bool {
    native::NATIVE || wine().is_some()
}

pub fn game_command(ws: &Workspace) -> Result<Command> {
    let mut start = if native::NATIVE {
        command(ws.game_exe())
    } else {
        let mut start = command(wine().context("Wine was not found.")?);
        start.arg(ws.game_exe());
        start
    };
    #[cfg(unix)]
    std::os::unix::process::CommandExt::process_group(&mut start, 0);
    start.current_dir(ws.game_out()).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
    Ok(start)
}

pub fn is_built(ws: &Workspace) -> bool {
    ws.game_exe().is_file()
}

/// The version the game was built from, if it is not this builder's. Empty if it is from before versions were noted.
/// Not for a clone, where tools/build.ps1 or tools/build.sh builds without noting it.
pub fn other_version(ws: &Workspace) -> Option<String> {
    noted_version(ws, is_built(ws), &ws.game_out().join(VERSION_FILE))
}

pub(crate) fn noted_version(ws: &Workspace, built: bool, file: &Path) -> Option<String> {
    let version = fs::read_to_string(file).unwrap_or_default().trim().to_owned();
    (ws.is_kit && built && version != env!("CARGO_PKG_VERSION")).then_some(version)
}

/// What stops the game from starting, if anything.
pub fn problem(ws: &Workspace) -> Option<String> {
    setup_problem(ws).or_else(|| needs_mii(ws).then(|| "Make your own Mii first: it is who you play as.".into()))
}

/// The same without the player's Mii.
pub fn setup_problem(ws: &Workspace) -> Option<String> {
    if !is_built(ws) {
        return Some("The game is not built yet.".into());
    }
    // The game also accepts a disc somewhere else, named in Config.toml; it reports a bad one itself.
    if !ws.game_out().join("disc/sys/fst.bin").is_file() && !names_disc(ws) {
        return Some("The game has no disc folder. Run \"Compile the game\" on the Build page again.".into());
    }
    let fonts = missing_fonts(ws);
    if !fonts.is_empty() {
        let what = if fonts.len() == FONT_NAMES.len() { "Add your Wii system fonts" } else { "Add the other Wii system font" };
        return Some(format!("{what} first: {}.", fonts.join(", ")));
    }
    if !can_start_games() {
        return Some("The game is a Windows program. Install Wine to start it from here.".into());
    }
    None
}

/// Whether nobody has made a Mii yet. The six that the game brings do not count. A database
/// that cannot be read is left for the game to deal with.
pub fn needs_mii(ws: &Workspace) -> bool {
    ws.mii_database().and_then(|path| MiiDatabase::load_or_empty(&path)).is_ok_and(|miis| !miis.has_own_mii())
}

fn names_disc(ws: &Workspace) -> bool {
    fs::read_to_string(ws.config_path()).is_ok_and(|t| t.lines().any(|l| l.trim_start().starts_with("dvd_root")))
}

pub fn start(ws: &Workspace) -> Result<Child> {
    spawn(game_command(ws)?)
}

/// Starts the game for the build check, which may run without a headset. Everything else needs one.
pub fn start_smoke_test(ws: &Workspace) -> Result<Child> {
    let mut command = game_command(ws)?;
    command.arg("--smoke-test");
    spawn(command)
}

fn spawn(mut command: Command) -> Result<Child> {
    command.spawn().context("The game could not be started")
}

pub fn newest_log(ws: &Workspace) -> Option<PathBuf> {
    fs::read_dir(ws.user_data().join("Logs")).ok()?.flatten()
        .filter(|d| d.file_name().to_string_lossy().starts_with("base_"))
        .map(|d| d.path().join("console.log"))
        .filter_map(|f| Some((f.metadata().ok()?.modified().ok()?, f)))
        .max().map(|(_, f)| f)
}
