use crate::config::write_atomic;
use crate::native;
use crate::process::{command, Cancel, Log};
use crate::Workspace;
use anyhow::{bail, Context, Result};
use sha2::{Digest, Sha256};
use std::collections::BTreeMap;
use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;
use ureq::tls::{RootCerts, TlsConfig, TlsProvider};

#[derive(Clone, Debug)]
pub struct BuildTool {
    pub name: &'static str,
    pub url: String,
    pub size: u64,
    pub sha256: String,
    /// A file that exists once the tool is in place.
    pub proof: &'static str,
    /// Where an archive is unpacked, or None when the download is `proof` itself.
    pub folder: Option<&'static str>,
    /// The folder inside the archive that holds the tool ("" for its root).
    pub inner: &'static str,
}

/// A build tool's file for one system. Sizes and hashes are the ones GitHub publishes for these release files.
type Entry = (&'static str, u64, &'static str, &'static str);

struct Set {
    dtk: Entry,
    llvm: Entry,
    cmake: Entry,
    ninja: Entry,
}

#[cfg(windows)]
const SET: Set = Set {
    dtk: ("dtk-windows-x86_64.exe", 8442880, "6a693e95aa4d30acccc673343302a4abdfa3146bd0fb15cb1a2bce924cbc782a", ""),
    llvm: ("llvm-mingw-20260616-ucrt-x86_64.zip", 187504083, "b9b68a4d276e16fa25802aaba458e4638f64b3884c290aaccdc2d87083b6ca35", "llvm-mingw-20260616-ucrt-x86_64"),
    cmake: ("cmake-4.3.3-windows-x86_64.zip", 52967828, "935ade9e5e8723583c07f44c5592cea2a1c8f65c56ca7e07b34c025c880e0bd6", "cmake-4.3.3-windows-x86_64"),
    ninja: ("ninja-win.zip", 291570, "07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65", ""),
};
#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
const SET: Set = Set {
    dtk: ("dtk-linux-x86_64", 9034920, "7c86b1994401bde0cad1d308e6c04cccb65e85453ccc5062ac12baab3b03d320", ""),
    llvm: ("llvm-mingw-20260616-ucrt-ubuntu-22.04-x86_64.tar.xz", 82188288, "534b92e067b22a6b4441f48ae9240a3341b17825d04d577eab0cf85c44b4deda", "llvm-mingw-20260616-ucrt-ubuntu-22.04-x86_64"),
    cmake: ("cmake-4.3.3-linux-x86_64.tar.gz", 64027235, "927b2368a946c37269c3a66225ab00544e756459cdd0b5d0da438694fb9ff802", "cmake-4.3.3-linux-x86_64"),
    ninja: ("ninja-linux.zip", 134040, "5749cbc4e668273514150a80e387a957f933c6ed3f5f11e03fb30955e2bbead6", ""),
};
#[cfg(all(target_os = "linux", target_arch = "aarch64"))]
const SET: Set = Set {
    dtk: ("dtk-linux-aarch64", 8052152, "889a551d57916772f21a29c997579e0508f268c96bcbc946a0a66bff029cf97c", ""),
    llvm: ("llvm-mingw-20260616-ucrt-ubuntu-22.04-aarch64.tar.xz", 77130392, "e7e5d135d93d3f2a3beaaea633a5b0e66ac75391a53feae654391913dd76102b", "llvm-mingw-20260616-ucrt-ubuntu-22.04-aarch64"),
    cmake: ("cmake-4.3.3-linux-aarch64.tar.gz", 51275212, "9ea38356dbd3e32e51029a3e09a0f2f8e117ef4fbcaad7a21ffb36409bbd5cb4", "cmake-4.3.3-linux-aarch64"),
    ninja: ("ninja-linux-aarch64.zip", 126256, "fd2cacc8050a7f12a16a2e48f9e06fca5c14fc4c2bee2babb67b58be17a607fc", ""),
};
#[cfg(target_os = "macos")]
const SET: Set = Set {
    #[cfg(target_arch = "aarch64")]
    dtk: ("dtk-macos-arm64", 8512048, "5ba1fd76adf937847277a1ebe2238b698df0020c3dbbde23ecb126f00fb10353", ""),
    #[cfg(target_arch = "x86_64")]
    dtk: ("dtk-macos-x86_64", 9411040, "84bcab745a070bb970cf4bc0d69ddce9f6a58d5de257999ccc8adfa1567d17c9", ""),
    llvm: ("llvm-mingw-20260616-ucrt-macos-universal.tar.xz", 121918488, "2cab02a2e964bd4aae981150a45985d07c657cfa8d244959eb9e2dcc5eedd7b1", "llvm-mingw-20260616-ucrt-macos-universal"),
    cmake: ("cmake-4.3.3-macos-universal.tar.gz", 87452640, "5221a13450c7a0219a2a0d1b6c9085eb06489721fafd8488ccebc1584175d2fb", "cmake-4.3.3-macos-universal/CMake.app/Contents"),
    ninja: ("ninja-mac.zip", 314051, "c99048673aa765960a99cf10c6ddb9f1fad506099ff0a0e137ad8960a88f321b", ""),
};

/// Google's adb, which is only made for these.
#[cfg(windows)]
const ADB_ZIP: Option<Entry> = Some(("platform-tools_r37.0.3-win.zip", 8188601, "89d108360a3bf2924d3bea837239edaccc22fd6ff5befd3787c4348a9fe4f09d", "platform-tools"));
#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
const ADB_ZIP: Option<Entry> = Some(("platform-tools_r37.0.3-linux.zip", 9571024, "214548146cadb2ca3508143d8a1d4be4c59de5bb837253e3ede89ed74cf450d1", "platform-tools"));
#[cfg(target_os = "macos")]
const ADB_ZIP: Option<Entry> = Some(("platform-tools_r37.0.3-darwin.zip", 16597626, "df21339b9371fef9b19264404338dc686f59a88a1dce634b963da344909001d6", "platform-tools"));
#[cfg(not(any(windows, target_os = "macos", all(target_os = "linux", target_arch = "x86_64"))))]
const ADB_ZIP: Option<Entry> = None;

macro_rules! exe {
    ($path:literal) => {
        if cfg!(windows) { concat!($path, ".exe") } else { $path }
    };
}
pub const DTK: &str = exe!("tools/bin/dtk");
pub const CMAKE: &str = exe!("tools/portable-tools/CMake/bin/cmake");
pub const NINJA: &str = exe!("tools/portable-tools/Ninja/ninja");
pub const ADB: &str = exe!("tools/portable-tools/platform-tools/adb");
/// Folders put in front of PATH for every build step.
pub const PATHS: [&str; 3] = ["tools/portable-tools/llvm-mingw/bin", "tools/portable-tools/Ninja", "tools/portable-tools/CMake/bin"];

/// The build tools, at the versions of docs/guide/building.md.
pub fn all() -> Vec<BuildTool> {
    let tool = |name, base: &str, (file, size, sha256, inner): Entry, proof, folder| BuildTool {
        name, url: format!("https://github.com/{base}/{file}"), size, sha256: sha256.into(), proof, folder, inner,
    };
    vec![
        tool("decomp-toolkit 1.8.4", "encounter/decomp-toolkit/releases/download/v1.8.4", SET.dtk, DTK, None),
        tool("LLVM-MinGW 20260616", "mstorsjo/llvm-mingw/releases/download/20260616", SET.llvm,
            exe!("tools/portable-tools/llvm-mingw/bin/clang"), Some("tools/portable-tools/llvm-mingw")),
        tool("CMake 4.3.3", "Kitware/CMake/releases/download/v4.3.3", SET.cmake, CMAKE, Some("tools/portable-tools/CMake")),
        tool("Ninja 1.13.2", "ninja-build/ninja/releases/download/v1.13.2", SET.ninja,
            NINJA, Some("tools/portable-tools/Ninja")),
    ]
}

/// What a released builder needs for the Quest: no CMake, but adb. (And the parts of the NDK, see ndk.rs.)
pub fn for_quest() -> Vec<BuildTool> {
    let mut tools: Vec<_> = all().into_iter().filter(|t| t.proof != CMAKE).collect();
    tools.extend(ADB_ZIP.map(|(file, size, sha256, inner)| BuildTool {
        name: "adb 37.0.3", url: format!("https://dl.google.com/android/repository/{file}"), size, sha256: sha256.into(),
        proof: ADB, folder: Some("tools/portable-tools/platform-tools"), inner,
    }));
    tools
}

/// The SHA-256 of the download that each tool came from, by its proof.
const INSTALLED: &str = "tools/portable-tools/installed.json";
const COMPILER: &str = "tools/portable-tools/llvm-mingw";

type Installed = BTreeMap<String, String>;

fn installed(ws: &Workspace) -> Installed {
    fs::read(ws.at(INSTALLED)).ok().and_then(|text| serde_json::from_slice(&text).ok()).unwrap_or_default()
}

/// Those that are not there, or are there in another version than this builder wants. A tool without a record was put
/// there by hand or by an older builder, and is good enough.
pub fn missing(ws: &Workspace, tools: Vec<BuildTool>) -> Vec<BuildTool> {
    let installed = installed(ws);
    tools.into_iter().filter(|t| !ws.at(t.proof).is_file() || installed.get(t.proof).is_some_and(|sha256| *sha256 != t.sha256)).collect()
}

/// Notes the versions of tools that have no record, before a newer builder takes over that may want others.
pub fn record_versions(ws: &Workspace) -> Result<()> {
    let mut installed = installed(ws);
    for tool in all().into_iter().chain(for_quest()).filter(|t| ws.at(t.proof).is_file()) {
        installed.entry(tool.proof.into()).or_insert(tool.sha256);
    }
    save_installed(ws, &installed)
}

fn save_installed(ws: &Workspace, installed: &Installed) -> Result<()> {
    write_atomic(&ws.at(INSTALLED), serde_json::to_string_pretty(installed)?.as_bytes())
}

/// A running adb keeps its folder from being moved. The next command for the headset starts it again.
pub fn stop_adb(ws: &Workspace) {
    let adb = ws.at(ADB);
    if adb.is_file() {
        let _ = command(adb).arg("kill-server").current_dir(std::env::temp_dir()).status();
    }
}

/// Downloads the tools that are missing or have another version, checks them and puts them in place.
pub fn install(ws: &Workspace, tools: Vec<BuildTool>, log: Log, cancel: &Cancel) -> Result<()> {
    for tool in missing(ws, tools) {
        let folder = tool.folder.map(|f| ws.at(f));
        if let Some(folder) = &folder {
            if !ws.at(tool.proof).is_file() && fs::read_dir(folder).is_ok_and(|mut d| d.next().is_some()) {
                bail!("{} exists but does not contain {}. Move or delete that folder, then try again.", folder.display(), tool.name);
            }
        }
        let file = ws.at("tools/downloads").join(tool.url.rsplit('/').next().unwrap());
        log(&format!("Downloading {} ({:.1} MB) from {}...", tool.name, tool.size as f64 / 1e6,
            tool.url.split('/').nth(2).unwrap_or_default()));
        let hash = download(&tool.url, &file, tool.size, log, cancel)?;
        if hash != tool.sha256 {
            fs::remove_file(&file)?;
            bail!("The download of {} is not the expected file (SHA-256 {hash}).", tool.name);
        }
        let proof = ws.at(tool.proof);
        match folder {
            None => {
                fs::create_dir_all(proof.parent().unwrap())?;
                fs::rename(&file, &proof)?;
            }
            Some(folder) => {
                log(&format!("Unpacking {}...", tool.name));
                let old = folder.with_extension("old");
                if old.exists() {
                    fs::remove_dir_all(&old)?;
                }
                if proof.is_file() {
                    if tool.proof == ADB {
                        stop_adb(ws);
                    }
                    rename(&folder, &old)?;
                }
                let unpacked = unpack(&file, tool.inner, &folder, |_| true, cancel);
                if old.exists() {
                    if unpacked.is_err() {
                        rename(&old, &folder)?;
                    } else {
                        fs::remove_dir_all(&old)?;
                        if tool.folder == Some(COMPILER) {
                            log("This is another compiler, so everything is compiled again.");
                            for made in [native::BUILD, "build/quest"].map(|f| ws.at(f)).iter().filter(|f| f.exists()) {
                                fs::remove_dir_all(made)?;
                            }
                        }
                    }
                }
                unpacked?;
                fs::remove_file(&file)?;
            }
        }
        if !proof.is_file() {
            bail!("{} did not contain {}.", tool.name, tool.proof);
        }
        #[cfg(unix)]
        fs::set_permissions(&proof, std::os::unix::fs::PermissionsExt::from_mode(0o755))?;
        let mut installed = installed(ws);
        installed.insert(tool.proof.into(), tool.sha256);
        save_installed(ws, &installed)?;
    }
    Ok(())
}

pub(crate) fn agent() -> ureq::Agent {
    let tls = TlsConfig::builder().provider(TlsProvider::NativeTls).root_certs(RootCerts::PlatformVerifier).build();
    ureq::Agent::config_builder()
        .tls_config(tls)
        .user_agent(concat!("ViiSportsBuilder/", env!("CARGO_PKG_VERSION")))
        .timeout_connect(Some(Duration::from_secs(30)))
        .timeout_recv_response(Some(Duration::from_secs(60)))
        .build().into()
}

/// Copies a download. With a size, reports every tenth of it.
fn receive(mut from: impl Read, size: u64, log: Log, cancel: &Cancel, mut keep: impl FnMut(&[u8]) -> Result<()>) -> Result<()> {
    let mut buffer = vec![0; 1 << 17];
    let (mut total, mut reported) = (0, 0);
    loop {
        cancel.check()?;
        let read = from.read(&mut buffer).context("The download was interrupted")?;
        if read == 0 {
            return Ok(());
        }
        keep(&buffer[..read])?;
        total += read as u64;
        if size > 0 && total * 10 / size > reported {
            reported = total * 10 / size;
            log(&format!("  {}%", reported * 10));
        }
    }
}

/// Downloads to `target` and returns the file's SHA-256.
pub fn download(url: &str, target: &Path, size: u64, log: Log, cancel: &Cancel) -> Result<String> {
    fs::create_dir_all(target.parent().unwrap())?;
    let from = agent().get(url).call().with_context(|| format!("{url} could not be downloaded"))?.into_body().into_reader();
    let result = (|| {
        let mut to = File::create(target)?;
        let mut hash = Sha256::new();
        receive(from, size, log, cancel, |part| {
            hash.update(part);
            Ok(to.write_all(part)?)
        })?;
        Ok(format!("{:x}", hash.finalize()))
    })();
    if result.is_err() {
        let _ = fs::remove_file(target);
    }
    result
}

/// Downloads a part of a file into memory.
pub fn download_range(url: &str, from: u64, length: u64, log: Log, cancel: &Cancel) -> Result<Vec<u8>> {
    let response = agent().get(url).header("Range", format!("bytes={from}-{}", from + length - 1)).call()
        .with_context(|| format!("{url} could not be downloaded"))?;
    if response.status() != 206 {
        bail!("{url} cannot be downloaded in parts here.");
    }
    let mut data = Vec::with_capacity(length as usize);
    receive(response.into_body().into_reader(), if length > 1 << 22 { length } else { 0 }, log, cancel, |part| {
        data.extend_from_slice(part);
        Ok(())
    })?;
    if data.len() as u64 != length {
        bail!("The download was interrupted");
    }
    Ok(data)
}

/// Unpacks next to the destination and renames, so an interrupted setup never looks complete. `keep` can leave out
/// files of a zip by their name.
pub fn unpack(archive: &Path, inner: &str, folder: &Path, keep: impl Fn(&str) -> bool, cancel: &Cancel) -> Result<()> {
    let mut name = folder.as_os_str().to_owned();
    name.push(".partial");
    let partial = PathBuf::from(name);
    if partial.exists() {
        fs::remove_dir_all(&partial)?;
    }
    fs::create_dir_all(&partial)?;
    if archive.extension().is_some_and(|e| e == "zip") {
        let mut zip = zip::ZipArchive::new(File::open(archive)?)?;
        for i in 0..zip.len() {
            cancel.check()?;
            let mut entry = zip.by_index(i)?;
            let Some(path) = entry.enclosed_name() else { bail!("The archive has an unsafe path: {}", entry.name()) };
            if entry.is_dir() || !keep(&path.file_name().unwrap_or_default().to_string_lossy()) {
                continue;
            }
            let target = partial.join(path);
            fs::create_dir_all(target.parent().unwrap())?;
            std::io::copy(&mut entry, &mut File::create(&target)?)?;
        }
    } else {
        // Only used on Linux and macOS, for files whose hash was just checked. tar keeps links and permissions.
        let status = command("tar").arg("-xf").arg(archive).arg("-C").arg(&partial).status().context("tar could not be started")?;
        if !status.success() {
            bail!("tar could not unpack {} (are tar and xz installed?)", archive.display());
        }
    }
    if folder.exists() {
        fs::remove_dir(folder)?; // empty, or this fails
    }
    rename(&partial.join(inner), folder)?;
    if partial.exists() {
        fs::remove_dir_all(&partial)?;
    }
    Ok(())
}

/// Renames a folder, or a file over an old one. A virus scanner may still have new files in it open on Windows, so this tries for a while.
pub fn rename(from: &Path, to: &Path) -> Result<()> {
    let from: PathBuf = from.components().collect();
    for attempt in 0.. {
        match fs::rename(&from, to) {
            Ok(()) => break,
            Err(_) if attempt < 25 => std::thread::sleep(Duration::from_millis(200)),
            Err(e) => return Err(e).with_context(|| format!("{} could not be moved to {}", from.display(), to.display())),
        }
    }
    Ok(())
}

pub fn sha256_file(path: &Path) -> Result<String> {
    let mut hash = Sha256::new();
    std::io::copy(&mut File::open(path).with_context(|| format!("{} could not be read", path.display()))?, &mut hash)?;
    Ok(format!("{:x}", hash.finalize()))
}
