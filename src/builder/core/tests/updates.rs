use sha2::{Digest, Sha256};
use std::fs;
use std::io::{Read, Write};
use std::net::TcpListener;
use std::path::Path;
use viisports_core::native::GAME_EXE;
use viisports_core::process::Cancel;
use viisports_core::updates::{home, install, recover, Release, Source};
use viisports_core::{launcher, workspace, Workspace};

/// A stand-in for GitHub that gives these answers, one for each request.
fn serve(answers: Vec<(&'static str, Vec<u8>)>) -> (Source, std::thread::JoinHandle<Vec<String>>) {
    let server = TcpListener::bind("127.0.0.1:0").unwrap();
    let url = format!("http://{}", server.local_addr().unwrap());
    let thread = std::thread::spawn(move || answers.into_iter().map(|(status, body)| {
        let (mut client, _) = server.accept().unwrap();
        let mut request = Vec::new();
        while !request.ends_with(b"\r\n\r\n") {
            let mut byte = [0];
            client.read_exact(&mut byte).unwrap();
            request.push(byte[0]);
        }
        write!(client, "HTTP/1.1 {status}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len()).unwrap();
        client.write_all(&body).unwrap();
        String::from_utf8(request).unwrap()
    }).collect());
    (Source { latest: format!("{url}/latest"), releases: format!("{url}/releases") }, thread)
}

fn ask(status: &'static str, body: &str, current: &str) -> anyhow::Result<Option<Release>> {
    let (source, thread) = serve(vec![(status, body.into())]);
    let result = source.newer(current);
    assert!(thread.join().unwrap()[0].to_lowercase().contains("user-agent: viisportsbuilder/"));
    result
}

#[test]
fn only_a_newer_release_counts() {
    let newer = |tag: &str, current: &str| ask("200 OK", &format!(r#"{{"tag_name":"{tag}"}}"#), current).unwrap().map(|r| r.version);
    assert_eq!(newer("v0.1.1", "0.1.0").as_deref(), Some("0.1.1"));
    assert_eq!(newer("v0.10.0", "0.9.9").as_deref(), Some("0.10.0"));
    for tag in ["v0.1.0", "v0.0.9", "v0.2.0-rc1", "v0.2", "v+1.0.0", "v1.0.0/..", "latest", ""] {
        assert_eq!(newer(tag, "0.1.0"), None, "{tag}");
    }
}

#[test]
fn no_release_is_not_an_error_but_other_answers_are() {
    assert!(ask("404 Not Found", "{}", "0.1.0").unwrap().is_none());
    assert!(ask("403 Forbidden", "{}", "0.1.0").is_err());
    assert!(ask("200 OK", "<html>", "0.1.0").is_err());
    assert!(ask("200 OK", "{}", "0.1.0").is_err());
    // A package that cannot be checked is not installed.
    let release = ask("200 OK", r#"{"tag_name":"v0.2.0","assets":[{"name":"ViiSportsBuilder-0.2.0-win-x64.zip","size":5}]}"#, "0.1.0").unwrap().unwrap();
    assert!(release.package.is_none());
}

const TRANSLATOR: &str = "kit/src/translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.exe";

fn put(home: &Path, name: &str, text: &str) {
    fs::create_dir_all(home.join(name).parent().unwrap()).unwrap();
    fs::write(home.join(name), text).unwrap();
}

/// A builder that has built the game.
fn installed(home: &Path) -> Workspace {
    for (name, text) in [("ViiSportsBuilder.exe", "old"), ("README.txt", "old"), ("kit/projects/wsr/recomp.yml", "a"), ("kit/builder-kit.txt", "0.1.0\n"),
        ("kit/src/same.cpp", "same"), ("kit/src/changed.cpp", "old"), ("kit/src/removed.cpp", "old"), ("kit/tools/build.ps1", "old"), (TRANSLATOR, "old"),
        ("kit/src/translator/a.cs", "a"), ("kit/src/translator/a.csproj", "<a>\n<VersionPrefix>0.1.0</VersionPrefix>\n"),
        // Not in the release:
        ("kit/build/extracted/sys/main.dol", "game"), ("kit/build/generated/build_shards/shards.cmake", ""), ("kit/disc/mine.rvz", "disc"),
        ("kit/tools/bin/dtk.exe", "dtk"), ("kit/tools/portable-tools/x/y", "tool"),
        ("ViiSportsResort/UserData/save", "save"), ("mii-backups/a", "mii"), ("game-folder.txt", "")] {
        put(home, name, text);
    }
    let old = std::time::SystemTime::now() - std::time::Duration::from_secs(86400);
    for name in ["kit/src/same.cpp", "kit/src/changed.cpp", "kit/projects/wsr/recomp.yml"] {
        fs::File::options().write(true).open(home.join(name)).unwrap().set_modified(old).unwrap();
    }
    Workspace::new(home.join("kit")).unwrap()
}

fn package(version: &str) -> Vec<u8> {
    package_with(version, "a")
}

fn package_with(version: &str, translator_source: &str) -> Vec<u8> {
    let mut zip = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    for (name, text) in [("ViiSportsBuilder.exe", "new"), ("README.txt", "new"), ("NEW.txt", "new"), ("kit/projects/wsr/recomp.yml", "a"),
        ("kit/builder-kit.txt", version), ("kit/src/same.cpp", "same"), ("kit/src/changed.cpp", "new"), ("kit/tools/build.ps1", "new"), (TRANSLATOR, "new"),
        ("kit/src/translator/a.cs", translator_source), ("kit/src/translator/a.csproj", "<a>\r\n<VersionPrefix>0.2.0</VersionPrefix>\r\n")] {
        zip.start_file(format!("ViiSportsBuilder/{name}"), zip::write::SimpleFileOptions::default()).unwrap();
        zip.write_all(text.as_bytes()).unwrap();
    }
    zip.finish().unwrap().into_inner()
}

/// Updates to 0.2.0 with this package and returns what came of it.
fn update(ws: &Workspace, package: Vec<u8>, sha256: &str) -> anyhow::Result<std::path::PathBuf> {
    let answer = format!(r#"{{"tag_name":"v0.2.0","assets":[{{"name":"other"}},{{"name":"ViiSportsBuilder-0.2.0-win-x64.zip","size":{},"digest":"sha256:{sha256}"}}]}}"#,
        package.len());
    let (source, thread) = serve(vec![("200 OK", answer.into()), ("200 OK", package)]);
    let release = source.newer("0.1.0").unwrap().unwrap();
    let result = install(ws, &release, &|_| {}, &Cancel::default());
    assert!(thread.join().unwrap()[1].starts_with("GET /releases/download/v0.2.0/ViiSportsBuilder-0.2.0-win-x64.zip "));
    result
}

fn hash(data: &[u8]) -> String {
    format!("{:x}", Sha256::digest(data))
}

/// Every file with its text, except the updater's own.
fn files(home: &Path) -> Vec<(String, String)> {
    let mut all: Vec<_> = viisports_core::stage::files_in(home).unwrap().into_iter()
        .map(|f| (workspace::slashes(f.strip_prefix(home).unwrap()), String::from_utf8_lossy(&fs::read(&f).unwrap()).into_owned())).collect();
    all.sort();
    all
}

#[cfg(all(windows, target_arch = "x86_64"))]
#[test]
fn an_update_replaces_the_builder_and_keeps_everything_else() {
    let temp = tempfile::tempdir().unwrap();
    let ws = installed(temp.path());
    let at = |name: &str| temp.path().join(name);
    let text = |name: &str| fs::read_to_string(at(name)).unwrap();
    let time = |name: &str| at(name).metadata().unwrap().modified().unwrap();
    let (same, changed, project) = (time("kit/src/same.cpp"), time("kit/src/changed.cpp"), time("kit/projects/wsr/recomp.yml"));
    let new = package("0.2.0\n");
    assert_eq!(update(&ws, new.clone(), &hash(&new)).unwrap(), at("ViiSportsBuilder.exe"));
    for name in ["ViiSportsBuilder.exe", "README.txt", "NEW.txt", "kit/src/changed.cpp", "kit/tools/build.ps1", TRANSLATOR] {
        assert_eq!(text(name), "new", "{name}");
    }
    assert!(!at("kit/src/removed.cpp").exists());
    for (name, kept) in [("kit/build/extracted/sys/main.dol", "game"), ("kit/disc/mine.rvz", "disc"), ("kit/tools/bin/dtk.exe", "dtk"),
        ("kit/tools/portable-tools/x/y", "tool"), ("ViiSportsResort/UserData/save", "save"), ("mii-backups/a", "mii"), ("game-folder.txt", "")] {
        assert_eq!(text(name), kept, "{name}");
    }
    // Only what changed is compiled again. The translator is the same but for its version, so its work stays.
    assert_eq!((time("kit/src/same.cpp"), time("kit/projects/wsr/recomp.yml")), (same, project));
    assert!(time("kit/src/changed.cpp") > changed);
    assert!(at("kit/build/generated/build_shards/shards.cmake").exists());
    // The next builder can see which version of a tool is there.
    assert!(text("kit/tools/portable-tools/installed.json").contains("tools/bin/dtk"));

    // The new builder cleans up when it starts.
    assert!(at("update/old/ViiSportsBuilder.exe").is_file());
    let before: Vec<_> = files(temp.path()).into_iter().filter(|f| !f.0.starts_with("update/")).collect();
    recover(temp.path()).unwrap();
    assert!(!at("update").exists());
    assert_eq!(files(temp.path()), before);
}

#[cfg(all(windows, target_arch = "x86_64"))]
#[test]
fn a_bad_or_interrupted_update_changes_nothing() {
    use std::os::windows::fs::OpenOptionsExt;
    let temp = tempfile::tempdir().unwrap();
    let ws = installed(temp.path());
    let new = package_with("0.2.0\n", "changed");
    viisports_core::tools::record_versions(&ws).unwrap(); // the only thing an update leaves
    let before = files(temp.path());
    assert!(format!("{:#}", update(&ws, new.clone(), &hash(b"other")).unwrap_err()).contains("damaged"));
    assert_eq!(files(temp.path()), before);
    let other = package("0.3.0\n");
    assert!(format!("{:#}", update(&ws, other.clone(), &hash(&other)).unwrap_err()).contains("not version 0.2.0"));
    assert_eq!(files(temp.path()), before);

    // A file that another program holds makes a late move fail, after the kit was replaced.
    let held = fs::File::options().read(true).share_mode(1).open(temp.path().join("ViiSportsBuilder.exe")).unwrap();
    assert!(format!("{:#}", update(&ws, new.clone(), &hash(&new)).unwrap_err()).contains("Close every program"));
    drop(held);
    assert_eq!(files(temp.path()), before);

    // The power went out after some of the moves.
    let project = || temp.path().join("kit/projects/wsr/recomp.yml").metadata().unwrap().modified().unwrap();
    let old = project();
    update(&ws, new.clone(), &hash(&new)).unwrap();
    // This one has another translator, so the game is translated again.
    assert!(project() > old && !temp.path().join("kit/build/generated/build_shards/shards.cmake").exists());
    put(temp.path(), "kit/build/generated/build_shards/shards.cmake", ""); // the only file an update deletes
    fs::remove_file(temp.path().join("update/done")).unwrap();
    fs::rename(temp.path().join("ViiSportsBuilder.exe"), temp.path().join("update/new/ViiSportsBuilder.exe")).unwrap();
    recover(temp.path()).unwrap();
    assert_eq!(files(temp.path()), before);
}

#[cfg(all(windows, target_arch = "x86_64"))]
#[test]
fn a_kit_without_a_tools_folder_gets_all_of_the_old_one() {
    let temp = tempfile::tempdir().unwrap();
    let ws = installed(temp.path());
    let mut zip = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    for (name, text) in [("ViiSportsBuilder.exe", "new"), ("kit/projects/wsr/recomp.yml", "a"), ("kit/builder-kit.txt", "0.2.0")] {
        zip.start_file(format!("ViiSportsBuilder/{name}"), zip::write::SimpleFileOptions::default()).unwrap();
        zip.write_all(text.as_bytes()).unwrap();
    }
    let new = zip.finish().unwrap().into_inner();
    update(&ws, new.clone(), &hash(&new)).unwrap();
    assert_eq!(fs::read_to_string(temp.path().join("kit/tools/bin/dtk.exe")).unwrap(), "dtk");
}

#[test]
fn a_clone_does_not_replace_itself() {
    let temp = tempfile::tempdir().unwrap();
    put(temp.path(), "ViiSportsBuilder.exe", "");
    put(temp.path(), "kit/projects/wsr/recomp.yml", "");
    assert!(home(&Workspace::new(temp.path().join("kit")).unwrap()).is_none());
    // Something else in a folder of that name stays.
    put(temp.path(), "update/mine.txt", "mine");
    recover(temp.path()).unwrap();
    assert!(temp.path().join("update/mine.txt").is_file());
}

#[test]
fn a_game_from_another_version_is_noticed() {
    let temp = tempfile::tempdir().unwrap();
    let ws = installed(temp.path());
    assert_eq!(launcher::other_version(&ws), None);
    put(temp.path(), &format!("ViiSportsResort/{GAME_EXE}"), "");
    assert_eq!(launcher::other_version(&ws).as_deref(), Some("")); // from before versions were noted
    put(temp.path(), "ViiSportsResort/game-version.txt", "0.0.1\n");
    assert_eq!(launcher::other_version(&ws).as_deref(), Some("0.0.1"));
    put(temp.path(), "ViiSportsResort/game-version.txt", env!("CARGO_PKG_VERSION"));
    assert_eq!(launcher::other_version(&ws), None);
}
