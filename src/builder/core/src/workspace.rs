use crate::config::{write_atomic, GameConfig};
use crate::mii_db;
use crate::native::GAME_EXE;
use anyhow::{ensure, Context, Result};
use std::env::consts::EXE_SUFFIX;
use std::fs;
use std::path::{Path, PathBuf};

/// A file only the kit has. It holds the release's version.
pub const KIT_MARKER: &str = "builder-kit.txt";
const GAME_FOLDER: &str = "ViiSportsResort";

/// The sources to build from, and where the results go. They are either a clone of the repository, or the "kit"
/// folder that a released builder has next to its executable (made by tools/package_builder.py). The kit has the
/// repository's layout, plus the translator and Dawn already built.
#[derive(Clone, Debug)]
pub struct Workspace {
    pub root: PathBuf,
    pub is_kit: bool,
    /// Where the user keeps the game, when that is not the usual place.
    game_folder: Option<PathBuf>,
}

pub fn is_root(path: &Path) -> bool {
    path.join("projects/wsr/recomp.yml").is_file()
}

impl Workspace {
    pub fn new(root: impl AsRef<Path>) -> Result<Self> {
        let root = full_path(root.as_ref())?;
        let is_kit = root.join(KIT_MARKER).is_file();
        let mut ws = Self { root, is_kit, game_folder: None };
        let saved = ws.game_folder_file();
        // A relative path starts at the file, so the builder's folder can be moved together with the game in it.
        ws.game_folder = fs::read_to_string(&saved).ok()
            .map(|text| text.trim_start_matches('\u{feff}').trim().to_owned())
            .filter(|text| !text.is_empty())
            .and_then(|text| full_path(&saved.parent()?.join(text)).ok());
        Ok(ws)
    }

    /// The kit next to `start`, or the checkout containing it.
    pub fn find(start: &Path) -> Option<Self> {
        let kit = start.join("kit");
        if is_root(&kit) && kit.join(KIT_MARKER).is_file() {
            return Self::new(kit).ok();
        }
        start.ancestors().find(|p| is_root(p)).and_then(|p| Self::new(p).ok())
    }

    pub fn at(&self, relative: &str) -> PathBuf {
        self.root.join(relative.replace('/', std::path::MAIN_SEPARATOR_STR))
    }

    /// The same with forward slashes, as CMake wants it.
    pub fn cmake_path(&self, relative: &str) -> String {
        slashes(&self.at(relative))
    }

    // With a kit, what the user keeps is next to the builder, so the kit's build folder can be deleted.
    fn kept(&self, in_kit: &str, in_checkout: &str) -> PathBuf {
        match self.root.parent() {
            Some(home) if self.is_kit => home.join(in_kit),
            _ => self.at(in_checkout),
        }
    }

    /// The finished game. It is self-contained and can be moved anywhere.
    pub fn game_out(&self) -> PathBuf {
        self.game_folder.clone().unwrap_or_else(|| self.usual_game_out())
    }
    pub fn usual_game_out(&self) -> PathBuf {
        self.kept(GAME_FOLDER, "build/out")
    }
    fn game_folder_file(&self) -> PathBuf {
        self.kept("game-folder.txt", "build/game-folder.txt")
    }

    /// Uses the game in another folder, or builds it there from now on; None goes back to the usual place. Nothing is
    /// moved or deleted. A folder with other things in it gets a ViiSportsResort folder of its own.
    pub fn set_game_folder(&mut self, folder: Option<&Path>) -> Result<()> {
        let usual = self.usual_game_out();
        let folder = match folder {
            Some(folder) => full_path(folder)?,
            None => usual.clone(),
        };
        let usable = |f: &Path| f.join(GAME_EXE).is_file() || f == usual || is_empty(f);
        let folder = if usable(&folder) { folder } else { folder.join(GAME_FOLDER) };
        ensure!(usable(&folder), "{} has other files in it. Choose an empty folder, or one with {GAME_EXE}.", folder.display());
        ensure!(folder == usual || !folder.starts_with(&self.root),
            "{} is inside the builder's own files. Choose a folder outside {}.", folder.display(), self.root.display());
        let file = self.game_folder_file();
        if folder == usual {
            if file.exists() {
                fs::remove_file(&file)?;
            }
            self.game_folder = None;
        } else {
            let saved = file.parent().and_then(|home| folder.strip_prefix(home).ok()).unwrap_or(&folder);
            write_atomic(&file, format!("{}\n", saved.display()).as_bytes())?;
            self.game_folder = Some(folder);
        }
        Ok(())
    }
    pub fn game_exe(&self) -> PathBuf {
        self.game_out().join(GAME_EXE)
    }
    pub fn user_data(&self) -> PathBuf {
        self.game_out().join("UserData")
    }
    pub fn config_path(&self) -> PathBuf {
        self.user_data().join("Config.toml")
    }
    /// The game's virtual NAND: the one that Config.toml names, or its own.
    pub fn nand(&self) -> Result<PathBuf> {
        let named = GameConfig::new(self.config_path()).get("paths", "nand_root")?.unwrap_or_default();
        // In a TOML string with double quotes a backslash is written twice.
        Ok(self.user_data().join(if named.is_empty() { "NAND".into() } else { named.replace("\\\\", "\\") }))
    }
    pub fn nand_file(&self, file: &str) -> Result<PathBuf> {
        Ok(self.nand()?.join(file.replace('/', std::path::MAIN_SEPARATOR_STR)))
    }
    pub fn mii_database(&self) -> Result<PathBuf> {
        self.nand_file(mii_db::NAND_PATH)
    }
    pub fn mii_backups(&self) -> PathBuf {
        self.kept("mii-backups", "build/mii-backups")
    }
    pub fn save_backups(&self) -> PathBuf {
        self.kept("save-backups", "build/save-backups")
    }
    /// The finished Quest app. It contains the game.
    pub fn quest_app(&self) -> PathBuf {
        self.kept("ViiSportsQuest.apk", "src/android/app/build/outputs/apk/debug/app-debug.apk")
    }
    pub fn logs(&self) -> PathBuf {
        self.at("build/logs")
    }
    pub fn translator(&self) -> PathBuf {
        self.at(&format!("src/translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli{EXE_SUFFIX}"))
    }
    pub fn extracted(&self) -> PathBuf {
        self.at("build/extracted")
    }
    pub fn default_disc(&self) -> PathBuf {
        self.at("disc/wii_sports_resort.rvz")
    }
    pub fn default_us_disc(&self) -> PathBuf {
        self.at("disc/wii_sports_resort_usa.rvz")
    }
}

/// Not canonicalize: on Windows that gives a \\?\ path, which CMake and the translator do not accept. Collecting the
/// components gives native separators and drops a trailing one.
fn full_path(path: &Path) -> Result<PathBuf> {
    Ok(std::path::absolute(path).with_context(|| format!("{} is not a usable folder", path.display()))?.components().collect())
}

/// Also true for a folder that does not exist yet.
fn is_empty(folder: &Path) -> bool {
    match fs::read_dir(folder) {
        Ok(mut entries) => entries.next().is_none(),
        Err(error) => error.kind() == std::io::ErrorKind::NotFound,
    }
}

pub fn slashes(path: &Path) -> String {
    let text = path.to_string_lossy();
    if cfg!(windows) { text.replace('\\', "/") } else { text.into_owned() }
}
