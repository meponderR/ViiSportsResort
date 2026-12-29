//! The steps of docs/guide/building.md.
use crate::config::write_atomic;
use crate::native;
use crate::process::{self, find_on_path, Cancel, Log};
use crate::quest::{adb, android_sdk, Headset};
use crate::workspace::slashes;
use crate::{launcher, ndk, quest_build, stage, tools, us_text, Workspace};
use anyhow::{bail, ensure, Context, Result};
use serde::{Deserialize, Serialize};
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::SystemTime;

pub const MAIN_DOL_SHA256: &str = "855e4ffe4f8d69d172c44b05ec3a4ddb89645bebfadca41c98effab69111d448";
pub const FONT_NAMES: [&str; 2] = ["font_western.bin", "font_japanese.bin"];
const NEEDED_GIGABYTES: u64 = 10;

#[derive(Clone, Debug, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct BuildOptions {
    pub quest: bool,
    pub disc: String,
    /// The American disc image, for its text. Not needed.
    pub us_disc: String,
    pub smoke_test: bool,
    pub jobs: usize,
    pub install: bool,
    pub push_data: bool,
    pub launch: bool,
}

#[derive(Clone, Debug, Serialize)]
pub struct Step {
    pub id: &'static str,
    pub title: &'static str,
    pub done: bool,
}

/// A tool or input the build needs, and where it should be.
#[derive(Clone, Debug, Serialize)]
pub struct Requirement {
    pub id: &'static str,
    pub name: String,
    pub ok: bool,
    /// The build works without it.
    pub optional: bool,
    pub detail: String,
}

/// Compile jobs this PC has the memory for: development used 8 jobs with 64 GB, so about 8 GB for each.
pub fn default_jobs() -> usize {
    let mut system = sysinfo::System::new();
    system.refresh_memory();
    let gigabytes = (system.total_memory() as f64 / (1u64 << 30) as f64).round() as usize;
    let processors = std::thread::available_parallelism().map_or(1, |n| n.get());
    (gigabytes / 8).clamp(1, processors.min(8))
}

pub fn missing_fonts(ws: &Workspace) -> Vec<&'static str> {
    FONT_NAMES.into_iter().filter(|f| !ws.game_out().join(f).is_file()).collect()
}

/// Copies the user's Wii system fonts next to the game.
pub fn install_fonts(ws: &Workspace, files: &[PathBuf]) -> Result<()> {
    fs::create_dir_all(ws.game_out())?;
    let mut copied = 0;
    for file in files {
        let name = file.file_name().unwrap_or_default().to_string_lossy().to_lowercase();
        if FONT_NAMES.contains(&name.as_str()) {
            fs::copy(file, ws.game_out().join(name))?;
            copied += 1;
        }
    }
    ensure!(copied > 0, "Choose the files font_western.bin and font_japanese.bin.");
    Ok(())
}

fn modified(path: &Path) -> Option<SystemTime> {
    path.metadata().ok()?.modified().ok()
}

const CONFIGURED_WITH: &str = "builder-setup.txt";

macro_rules! args {
    ($($arg:expr),* $(,)?) => { [$(OsString::from($arg)),*] };
}

pub struct Pipeline<'a> {
    pub ws: &'a Workspace,
    pub options: &'a BuildOptions,
}

impl Pipeline<'_> {
    /// A released builder has the Quest app without the game in it. A clone makes the whole app, with PowerShell
    /// scripts and Android Studio.
    pub fn quest_available(ws: &Workspace) -> bool {
        if ws.is_kit { quest_build::has_kit(ws) } else { cfg!(windows) }
    }

    fn jobs(&self) -> usize {
        if (1..=128).contains(&self.options.jobs) { self.options.jobs } else { default_jobs() }
    }

    /// A file in the folder that the game is compiled in.
    fn compiled(&self, file: &str) -> PathBuf {
        self.ws.at(native::BUILD).join(file)
    }

    fn dawn(&self) -> PathBuf {
        self.ws.at(native::DAWN).join("aurora-dawn.json")
    }

    fn quest(&self) -> bool {
        self.options.quest && Self::quest_available(self.ws)
    }

    fn tools(&self) -> Vec<tools::BuildTool> {
        if self.quest() && self.ws.is_kit { tools::for_quest() } else { tools::all() }
    }

    fn missing_tools(&self) -> Vec<tools::BuildTool> {
        let mut missing = tools::missing(self.ws, self.tools());
        // One that is already on the computer is used before our own.
        if adb(self.ws).is_some_and(|a| a != self.ws.at(tools::ADB)) {
            missing.retain(|t| t.proof != tools::ADB);
        }
        missing
    }

    fn needs_ndk(&self) -> bool {
        self.quest() && self.ws.is_kit && !ndk::installed(self.ws)
    }

    pub fn steps(&self) -> Vec<Step> {
        let (ws, o) = (self.ws, self.options);
        let has = |path: &str| ws.at(path).is_file();
        let mut steps = Vec::new();
        let mut add = |id, title, done| steps.push(Step { id, title, done });
        add("tools", "Download the build tools", self.missing_tools().is_empty() && !self.needs_ndk());
        add("extract", "Extract the disc", has("build/extracted/sys/main.dol"));
        let us_text = self.has_us_text();
        let current = |file: PathBuf, wanted: String| fs::read_to_string(file).is_ok_and(|t| t == wanted);
        if us_text || !o.us_disc.is_empty() {
            add("us-text", "Add the American text", us_text
                && (!has(us_text::KEPT_FILE) || current(ws.at(us_text::REVISION_FILE), us_text::revision())));
        }
        // A released builder comes with these two.
        if !ws.is_kit {
            if native::NATIVE {
                // The Quest Dawn build reuses the source tree of the Windows one, so that is only needed with it.
                add("dawn", "Build Dawn (Vulkan)", self.dawn().is_file()
                    || self.quest() && has("tools/dawn-quest/aurora-dawn.json"));
            }
            add("translator", "Build the translator", ws.translator().is_file());
        }
        add("translate", "Translate the game", self.translated());
        if self.quest() {
            if ws.is_kit {
                add("compile-quest", "Compile the game", false);
                add("package", "Make the app", false);
            } else {
                add("dawn-quest", "Build Dawn for Quest", has("tools/dawn-quest/aurora-dawn.json"));
                add("apk", "Build the APK", false);
            }
            if o.install { add("install", "Install on the headset", false) }
            if o.push_data { add("push", "Copy game data to the headset", false) }
            if o.launch { add("launch", "Launch on the headset", false) }
        } else {
            add("shards", "Prepare the code", has("build/generated/build_shards/shards.cmake")
                && has("build/generated/data_sections_init.cpp") && self.configured());
            add("configure", "Set up the compiler", self.configured() && (!self.compiled(CONFIGURED_WITH).is_file()
                || current(self.compiled(CONFIGURED_WITH), self.configured_with())));
            add("build", "Compile the game", false);
        }
        steps
    }

    pub fn run(&self, step: &str, log: Log, cancel: &Cancel) -> Result<()> {
        let ws = self.ws;
        let jobs = self.jobs().to_string();
        let exec = |program: &Path, args: &[OsString]| self.exec(program, args, log, cancel);
        let script = |name: &str, args: &[OsString]| {
            let mut all = args!["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", ws.at(name)].to_vec();
            all.extend_from_slice(args);
            exec(Path::new("powershell.exe"), &all)
        };
        match step {
            "tools" => {
                tools::install(ws, self.missing_tools(), log, cancel)?;
                if self.needs_ndk() { ndk::install(ws, log, cancel)? }
                Ok(())
            }
            "extract" => self.extract(log, cancel),
            "us-text" => self.add_us_text(log, cancel),
            "dawn" if native::LINUX => exec(Path::new("bash"), &args![ws.at("tools/build_dawn_linux.sh"), "--jobs", jobs]),
            "dawn" => script("tools/build_dawn_vulkan.ps1", &args!["-Jobs", jobs]),
            "translator" => exec(Path::new("dotnet"), &args!["build", "src/translator/src/Translator.Cli", "-c", "Release"]),
            "translate" => {
                check_main_dol(&ws.extracted())?;
                exec(&ws.translator(), &args!["translate-recursive", "0x80006310", "--project", "projects/wsr/recomp.yml",
                    "--threads", jobs, "--output-metadata", "build/generated/base_translation_output.json"])?;
                Ok(fs::write(self.translation_stamp(), "")?)
            }
            "shards" => {
                exec(&ws.translator(), &args!["generate-data-init", "--project", "projects/wsr/recomp.yml"])?;
                self.emit_shards(log, cancel)
            }
            "configure" => self.configure(log, cancel),
            "build" => {
                // Again, because the native functions decide what is left out of the shards.
                self.emit_shards(log, cancel)?;
                exec(&ws.at(tools::CMAKE), &args!["--build", native::BUILD, "--target", "WiiCompiled", "-j", jobs])?;
                stage::stage(ws, log, cancel)?;
                if self.options.smoke_test { stage::smoke_test(ws, log, cancel)? }
                Ok(())
            }
            "dawn-quest" => script("tools/build_dawn_quest.ps1", &args!["-Jobs", jobs]),
            "apk" => script("tools/quest_build.ps1", &args!["-Jobs", jobs]),
            "compile-quest" => {
                exec(&ws.translator(), &args!["generate-data-init", "--project", "projects/wsr/recomp.yml"])?;
                self.emit_shards(log, cancel)?;
                quest_build::prepare(ws, self.jobs())?;
                exec(&ws.at(tools::NINJA), &args!["-f", quest_build::NINJA_FILE])
            }
            "package" => quest_build::package(ws, log, cancel),
            "install" => Headset::connect(ws)?.install(&ws.quest_app(), log, cancel),
            "push" => Headset::connect(ws)?.send_data(ws, log, cancel),
            "launch" => Headset::connect(ws)?.launch(),
            _ => bail!("Unknown step {step}"),
        }
    }

    fn exec(&self, program: &Path, args: &[OsString], log: Log, cancel: &Cancel) -> Result<()> {
        let name = program.file_name().unwrap_or_default().to_string_lossy();
        let shown: Vec<_> = args.iter().map(|a| a.to_string_lossy()).collect();
        log(&format!("> {name} {}", shown.join(" ")));
        let path: Vec<_> = tools::PATHS.iter().map(|p| self.ws.at(p)).collect();
        let code = process::run(program, args, &self.ws.root, &path, log, cancel)?;
        ensure!(code == 0, "{name} failed with exit code {code}.");
        Ok(())
    }

    fn translation_stamp(&self) -> PathBuf {
        self.ws.at("build/generated/builder_translated.stamp")
    }

    fn translated(&self) -> bool {
        let output = self.ws.at("build/generated/base_translation_output.json");
        let Some(changed) = modified(&self.ws.at("projects/wsr/recomp.yml")) else { return false };
        // The translator leaves unchanged output files alone, so also look at its function folder and at the stamp
        // this builder writes.
        output.is_file() && [output, self.ws.at("build/generated/functions"), self.translation_stamp()]
            .iter().any(|p| modified(p).is_some_and(|t| t >= changed))
    }

    fn extract(&self, log: Log, cancel: &Cancel) -> Result<()> {
        let disc = Path::new(&self.options.disc);
        ensure!(disc.is_file(), "Choose your disc image first.");
        // Into a temporary folder first, so an interrupted extraction or another game never looks finished.
        let extracted = self.ws.extracted();
        let partial = self.ws.at("build/extracted.partial");
        if partial.exists() {
            fs::remove_dir_all(&partial)?;
        }
        self.exec(&self.ws.at(tools::DTK), &args!["disc", "extract", disc, &partial], log, cancel)?;
        check_main_dol(&partial)?;
        if !extracted.exists() {
            return tools::rename(&partial, &extracted);
        }
        // Extracting again: replace the disc's own files and keep others, such as text_us.
        for file in stage::files_in(&partial)? {
            let target = extracted.join(file.strip_prefix(&partial)?);
            fs::create_dir_all(target.parent().unwrap())?;
            fs::rename(&file, &target)?;
        }
        Ok(fs::remove_dir_all(&partial)?)
    }

    fn has_us_text(&self) -> bool {
        self.ws.extracted().join(us_text::OUT_FILE).is_file()
    }

    /// Goes next to the disc's own files, which stay as they are. From there it gets into the game folder or to the headset.
    fn add_us_text(&self, log: Log, cancel: &Cancel) -> Result<()> {
        let disc = Path::new(&self.options.us_disc);
        let kept = self.ws.at(us_text::KEPT_FILE);
        ensure!(disc.is_file() || kept.is_file(), "Choose your American disc image first.");
        let pal = fs::read(self.ws.extracted().join(us_text::PAL_FILE)).context("Extract your PAL disc first")?;
        let folder = self.ws.at("build/builder/us-text");
        if folder.exists() {
            fs::remove_dir_all(&folder)?;
        }
        fs::create_dir_all(&folder)?;
        let result = (|| {
            let take = |name: &str, to: &str| {
                let mut from = disc.as_os_str().to_owned();
                from.push(format!(":{name}"));
                self.exec(&self.ws.at(tools::DTK), &args!["vfs", "cp", "--no-decompress", from, folder.join(to)], log, cancel)?;
                Ok::<_, anyhow::Error>(fs::read(folder.join(to))?)
            };
            let us = if disc.is_file() {
                let head = take("sys/boot.bin", "boot.bin")?;
                ensure!(head.starts_with(us_text::DISC_ID), "This disc is not the American Wii Sports Resort (RZTE01), but {}.",
                    String::from_utf8_lossy(&head[..head.len().min(6)]));
                take(us_text::US_FILE, "message.carc")?
            } else {
                fs::read(&kept)?
            };
            let (text, changed) = us_text::convert(&pal, &us)?;
            write_atomic(&self.ws.extracted().join(us_text::OUT_FILE), &text)?;
            write_atomic(&kept, &us)?;
            write_atomic(&self.ws.at(us_text::REVISION_FILE), us_text::revision().as_bytes())?;
            log(&format!("{changed} messages now have the American wording."));
            Ok(())
        })();
        let _ = fs::remove_dir_all(&folder);
        result
    }

    fn emit_shards(&self, log: Log, cancel: &Cancel) -> Result<()> {
        self.exec(&self.ws.translator(), &args!["emit-build-shards", "--project", "projects/wsr/recomp.yml",
            "--base-metadata", "build/generated/base_translation_output.json",
            "--base-functions-dir", "build/generated/functions",
            "--native-source-dir", "src/runtime/src", "--out", "build/generated/build_shards"], log, cancel)
    }

    // CMake, the shard list and the game data use full paths, so they are only good for the folder they were made in.
    fn configured_here(&self) -> bool {
        let Ok(cache) = fs::read_to_string(self.compiled("CMakeCache.txt")) else { return false };
        let here = self.ws.cmake_path("src/runtime");
        cache.lines().find_map(|l| l.strip_prefix("CMAKE_HOME_DIRECTORY:INTERNAL="))
            .is_some_and(|p| if cfg!(windows) { p.eq_ignore_ascii_case(&here) } else { p == here })
    }

    fn configured(&self) -> bool {
        self.configured_here() && self.compiled("build.ninja").is_file()
    }

    /// What another version of the builder may change about the setup of the compiler.
    fn configured_with(&self) -> String {
        let args: Vec<_> = self.configure_args().iter().map(|a| a.to_string_lossy().into_owned()).collect();
        // Another Dawn also needs its DLL in the build folder.
        args.join("\n") + "\n" + &tools::sha256_file(&self.dawn()).unwrap_or_default()
    }

    fn configure(&self, log: Log, cancel: &Cancel) -> Result<()> {
        let ws = self.ws;
        if self.compiled("CMakeCache.txt").is_file() && !self.configured_here() {
            log("This folder was moved since the last build: compiling again from the start.");
            fs::remove_dir_all(ws.at(native::BUILD))?;
        }
        let mut args = self.configure_args();
        args.push(format!("-DMKW_TRANSLATED_COMPILE_JOBS={}", self.jobs()).into());
        self.exec(&ws.at(tools::CMAKE), &args, log, cancel)?;
        Ok(fs::write(self.compiled(CONFIGURED_WITH), self.configured_with())?)
    }

    fn configure_args(&self) -> Vec<OsString> {
        let ws = self.ws;
        let mut args = args!["-S", "src/runtime", "-B", native::BUILD, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
            "-DMKW_GENERATED_DIR=".to_owned() + &ws.cmake_path("build/generated"),
            "-DMKW_TRANSLATED_SHARD_MANIFEST=".to_owned() + &ws.cmake_path("build/generated/build_shards/shards.cmake"),
            "-DFETCHCONTENT_SOURCE_DIR_DAWN_PREBUILT=".to_owned() + &ws.cmake_path(native::DAWN),
            "-DMKW_BUILD_TESTS=OFF"].to_vec();
        if native::NATIVE {
            args.extend(args!["-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++"]);
            if native::LINUX {
                // Its own linker, so that is not needed from the system.
                args.extend(args!["-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld"]);
            }
        } else {
            // The same compiler release makes the same Windows program from here.
            args.extend(args!["-DCMAKE_SYSTEM_NAME=Windows", "-DCMAKE_SYSTEM_PROCESSOR=AMD64",
                "-DCMAKE_C_COMPILER=x86_64-w64-mingw32-clang", "-DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-clang++",
                "-DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres"]);
        }
        args
    }

    /// The version of what was built before, if a build now would update it.
    pub fn other_version(&self) -> Option<String> {
        if self.quest() { quest_build::other_version(self.ws) } else { launcher::other_version(self.ws) }
    }

    pub fn requirements(&self) -> Vec<Requirement> {
        let ws = self.ws;
        let mut list = Vec::new();
        let mut add = |id, name: &str, ok, optional, detail: String|
            list.push(Requirement { id, name: name.into(), ok, optional, detail });

        let extracted = ws.at("build/extracted/sys/main.dol").is_file();
        let disc = Path::new(&self.options.disc);
        add("disc", "Your disc image", extracted || disc.is_file(), false, if disc.is_file() {
            disc.display().to_string()
        } else if extracted {
            "Already extracted".into()
        } else {
            "Wii Sports Resort, PAL RZTP01, Rev 0".into()
        });
        let us_disc = Path::new(&self.options.us_disc);
        add("us-disc", "American text", self.has_us_text() || us_disc.is_file(), true, if us_disc.is_file() {
            us_disc.display().to_string()
        } else if self.has_us_text() {
            "Added".into()
        } else {
            "If you want it: from your own American disc, RZTE01".into()
        });
        if !self.quest() || ws.is_kit {
            let missing = missing_fonts(ws);
            // They are put in the Quest app, which cannot get them later.
            add("fonts", "Wii system fonts", missing.is_empty(), !self.quest(), if missing.is_empty() {
                "Next to the game".into()
            } else {
                format!("Needed to play: {}", missing.join(", "))
            });
        }
        let missing = self.missing_tools();
        let size = missing.iter().map(|t| t.size).sum::<u64>() + if self.needs_ndk() { ndk::SIZE } else { 0 };
        add("tools", "Build tools", true, false, if size == 0 {
            "Downloaded".into()
        } else {
            format!("{} MB, downloaded by the first step", size / 1_000_000)
        });
        if !ws.is_kit {
            let dotnet = find_on_path("dotnet");
            add("dotnet", ".NET SDK", dotnet.is_some(), false, "Builds the translator".into());
            if native::NATIVE {
                let python = if native::LINUX { "python3" } else { "python" };
                add("python", "Python", find_on_path(python).is_some(), false, "Builds Dawn".into());
            } else {
                add("dawn", "Dawn for Windows", self.dawn().is_file(), false,
                    "Copy tools/dawn-vulkan from a Windows release's kit".into());
            }
        }
        let space = |list: &mut Vec<Requirement>| if let Some(free) = free_gigabytes(&ws.root) {
            list.push(Requirement { id: "space", name: "Free disk space".into(), ok: free >= NEEDED_GIGABYTES, optional: false,
                detail: format!("{free} GB free, {NEEDED_GIGABYTES} GB needed") });
        };
        if self.quest() && ws.is_kit {
            if !quest_build::is_compiled(ws) {
                space(&mut list);
            }
            return list;
        }
        if self.quest() {
            let sdk = android_sdk();
            add("ndk", &format!("Android NDK {}", ndk::VERSION), sdk.join("ndk").join(ndk::VERSION).is_dir(), false, "Android SDK Manager".into());
            add("android-cmake", "Android CMake 4.1.2", sdk.join("cmake/4.1.2").is_dir(), false, "Android SDK Manager".into());
            let programs = PathBuf::from(std::env::var_os("ProgramFiles").unwrap_or_default());
            add("jdk", "Android Studio JDK", ["Android Studio", "Android Studio1"].iter()
                .any(|d| programs.join("Android").join(d).join("jbr/bin/java.exe").is_file()), false, "Install Android Studio".into());
            add("sdl", "SDL3 AAR", fs::read_dir(ws.at("src/android/app/libs")).is_ok_and(|d| d.flatten().any(|f| {
                let name = f.file_name().to_string_lossy().into_owned();
                name.starts_with("SDL3") && name.ends_with(".aar")
            })), false, "src/android/app/libs".into());
            add("adb", "adb", adb(ws).is_some(), false, "Android platform-tools".into());
            return list;
        }
        if cfg!(windows) {
            let system = stage::system32();
            let ok = stage::MSVC_RUNTIME.iter().all(|f| system.join(f).is_file());
            add("vcredist", "Visual C++ runtime", ok, false,
                if ok { "Installed" } else { "Get it from aka.ms/vs/17/release/vc_redist.x64.exe" }.into());
        } else if native::LINUX {
            let missing = native::missing_packages();
            add("packages", "Development packages", missing.is_none(), false, missing.unwrap_or("Installed".into()));
        } else {
            let wine = launcher::wine();
            add("wine", "Wine", wine.is_some(), true, wine.map_or("Starts the game from here".into(), |w| w.display().to_string()));
        }
        if !self.configured() {
            space(&mut list);
        }
        list
    }
}

fn free_gigabytes(path: &Path) -> Option<u64> {
    let disks = sysinfo::Disks::new_with_refreshed_list();
    let path = slashes(path).to_lowercase();
    disks.iter().filter(|d| path.starts_with(&slashes(d.mount_point()).to_lowercase()))
        .max_by_key(|d| d.mount_point().as_os_str().len())
        .map(|d| d.available_space() >> 30)
}

fn check_main_dol(extracted: &Path) -> Result<()> {
    ensure!(tools::sha256_file(&extracted.join("sys").join("main.dol"))? == MAIN_DOL_SHA256,
        "This disc is not Wii Sports Resort PAL RZTP01 Rev 0 (main.dol does not match).");
    Ok(())
}
