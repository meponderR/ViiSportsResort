use std::cell::RefCell;
use std::fs;
use std::io::{Read, Write};
use std::net::TcpListener;
use std::path::PathBuf;
use viisports_core::config::GameConfig;
use viisports_core::miis::Miis;
use viisports_core::native::{BUILD, GAME_EXE};
use viisports_core::pipeline::{install_fonts, BuildOptions, Pipeline};
use viisports_core::process::{self, Cancel, Cancelled};
use viisports_core::tools::{self, BuildTool};
use viisports_core::{editor, launcher, settings, stage, workspace, Workspace};

struct Folder(tempfile::TempDir);
impl Folder {
    fn new() -> Self {
        Self(tempfile::tempdir().unwrap())
    }
    fn at(&self, relative: &str) -> PathBuf {
        self.0.path().join(relative).components().collect()
    }
    fn put(&self, relative: &str, text: &str) -> PathBuf {
        let path = self.at(relative);
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(&path, text).unwrap();
        path
    }
    fn kit(&self) -> Workspace {
        self.put("App/kit/projects/wsr/recomp.yml", "");
        self.put(&format!("App/kit/{}", workspace::KIT_MARKER), "1.0");
        Workspace::find(&self.at("App")).unwrap()
    }
}

fn steps(ws: &Workspace) -> Vec<viisports_core::pipeline::Step> {
    Pipeline { ws, options: &BuildOptions::default() }.steps()
}

#[test]
fn a_kit_next_to_the_builder_keeps_the_game_outside_it() {
    let temp = Folder::new();
    let ws = temp.kit();
    assert!(ws.is_kit);
    assert_eq!(ws.root, temp.at("App/kit"));
    assert_eq!(ws.game_out(), temp.at("App/ViiSportsResort"));
    assert_eq!(ws.mii_backups(), temp.at("App/mii-backups"));
    let ids: Vec<_> = steps(&ws).iter().map(|s| s.id).collect();
    assert_eq!(ids, ["tools", "extract", "translate", "shards", "configure", "build"]);
}

#[test]
fn a_checkout_is_found_from_inside_and_uses_its_build_folder() {
    let temp = Folder::new();
    temp.put("repo/projects/wsr/recomp.yml", "");
    let ws = Workspace::find(&temp.at("repo/src/bin")).unwrap();
    assert!(!ws.is_kit);
    assert_eq!(ws.game_out(), temp.at("repo/build/out"));
}

#[test]
fn the_game_folder_can_be_changed_and_is_remembered() {
    let temp = Folder::new();
    let mut ws = temp.kit();
    let again = || Workspace::find(&temp.at("App")).unwrap().game_out();
    temp.put(&format!("App/ViiSportsResort/{GAME_EXE}"), "old");

    // A moved game.
    temp.put(&format!("Moved/{GAME_EXE}"), "");
    ws.set_game_folder(Some(&temp.at("Moved"))).unwrap();
    assert_eq!((ws.game_out(), again()), (temp.at("Moved"), temp.at("Moved")));
    assert!(launcher::is_built(&ws));
    assert_eq!(ws.mii_backups(), temp.at("App/mii-backups"));

    // An empty or new folder is used itself; one with other things in it gets a folder for the game.
    fs::create_dir_all(temp.at("Empty")).unwrap();
    for (chosen, used) in [("Empty", "Empty"), ("New", "New"), ("Games", "Games/ViiSportsResort")] {
        temp.put("Games/other.txt", "");
        ws.set_game_folder(Some(&temp.at(chosen))).unwrap();
        assert_eq!((ws.game_out(), again()), (temp.at(used), temp.at(used)));
        assert!(!launcher::is_built(&ws));
    }

    // Refused, and the last choice stays.
    temp.put("Taken/other.txt", "");
    temp.put("Taken/ViiSportsResort/other.txt", "");
    for bad in ["Taken", "App/kit/build/game"] {
        assert!(ws.set_game_folder(Some(&temp.at(bad))).is_err());
        assert_eq!(again(), temp.at("Games/ViiSportsResort"));
    }

    // A folder next to the builder moves with it.
    ws.set_game_folder(Some(&temp.at("App/Mine"))).unwrap();
    assert_eq!(fs::read_to_string(temp.at("App/game-folder.txt")).unwrap(), "Mine\n");

    // The usual place, chosen in either way.
    ws.set_game_folder(None).unwrap();
    assert_eq!((ws.game_out(), again()), (temp.at("App/ViiSportsResort"), temp.at("App/ViiSportsResort")));
    ws.set_game_folder(Some(&temp.at("App/Mine"))).unwrap();
    ws.set_game_folder(Some(&temp.at("App"))).unwrap();
    assert_eq!(ws.game_out(), ws.usual_game_out());
    assert!(!temp.at("App/game-folder.txt").exists());
    assert_eq!(fs::read_to_string(temp.at(&format!("App/ViiSportsResort/{GAME_EXE}"))).unwrap(), "old");
}

#[test]
fn config_changes_one_value_and_keeps_the_rest() {
    let temp = Folder::new();
    let path = temp.put("Config.toml", "# mine\n[vr_other]\nenabled = false\n\n[vr]\nenabled = false # note\nview = \"left\"\n\n[game]\n");
    let config = GameConfig::new(path.clone());
    assert_eq!(config.get("vr", "enabled").unwrap().as_deref(), Some("false"));
    config.set("vr", "enabled", "true").unwrap();
    config.set("vr", "required", "true").unwrap();
    config.set("vr", "view", "\"both\"").unwrap();
    config.set("game", "us_text", "false").unwrap();
    config.set("new", "key", "1").unwrap();
    assert_eq!(fs::read_to_string(path).unwrap(), "# mine\n[vr_other]\nenabled = false\n\n[vr]\nrequired = true\n\
        enabled = true # note\nview = \"both\"\n\n[game]\nus_text = false\n\n[new]\nkey = 1\n");
    assert_eq!(config.get("vr", "view").unwrap().as_deref(), Some("both"));
    assert_eq!(config.get("vr", "missing").unwrap(), None);
}

#[test]
fn settings_are_read_checked_and_written_as_the_game_wants_them() {
    let temp = Folder::new();
    let missing = GameConfig::new(temp.at("None.toml"));
    assert!(settings::set(&missing, "muted", "true").is_err());
    assert!(!missing.exists());

    let path = temp.put("Config.toml", "[video]\nframe_interpolation_fps = 0\n[vr]\nframe_interpolation_fps = 90\nrender_scale = 0.8\n\
        mirror_view = \"sideways\"\n[audio]\nvolume = 1\n");
    let config = GameConfig::new(path.clone());
    let shown = settings::read(&config);
    for (id, value) in [("interpolation", "90"), ("renderScale", "80"), ("mirrorView", "left"), ("volume", "100"),
        ("refreshRate", "0"), ("muted", "false"), ("showFps", "false"), ("usText", "true"),
        ("recording", "false"), ("recordingSteady", "false")] {
        assert_eq!(shown[id], value, "{id}");
    }
    assert_eq!(shown.len(), 10);

    for (id, value) in [("recording", "true"), ("recordingSteady", "true"),
        ("interpolation", "0"), ("renderScale", "125"), ("mirrorView", "none"), ("volume", "45"),
        ("refreshRate", "120"), ("muted", "true"), ("showFps", "true"), ("usText", "false")] {
        settings::set(&config, id, value).unwrap();
        assert_eq!(settings::read(&config)[id], value, "{id}");
    }
    let before = fs::read_to_string(&path).unwrap();
    for line in ["[video]\nshow_fps = true\nframe_interpolation_fps = 0", "[vr]\nrefresh_rate = 120\nrecording_steady = true\nrecording_mode = true\nframe_interpolation_fps = 0",
        "render_scale = 1.25", "mirror_view = \"none\"", "volume = 0.45", "[game]\nus_text = false"] {
        assert!(before.contains(line), "{line} is not in\n{before}");
    }
    for (id, value) in [("interpolation", "60"), ("renderScale", "10"), ("mirrorView", "x\"\n"), ("volume", "101"),
        ("refreshRate", "10"), ("muted", "yes"), ("other", "1")] {
        assert!(settings::set(&config, id, value).is_err(), "{id}");
    }
    assert_eq!(fs::read_to_string(&path).unwrap(), before);
}

#[test]
fn a_config_that_names_the_extracted_disc_uses_the_staged_one() {
    let temp = Folder::new();
    let extracted = temp.at("build/extracted");
    let full = extracted.to_string_lossy();
    let mut ways = vec![format!("\"{}\"", full.replace('\\', "/")), format!("'{full}/'")];
    if cfg!(windows) {
        ways.push(format!("\"{}\"", full.replace('\\', "\\\\")));
    }
    for way in ways {
        let path = temp.put("Config.toml", &format!("[game]\ndvd_root = {way} # mine\nother = 1\n"));
        stage::use_staged_disc(&path, &extracted, &|_| {}).unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "[game]\ndvd_root = \"../disc\" # mine\nother = 1\n", "{way}");
    }
    let path = temp.put("Config.toml", "dvd_root = \"D:/elsewhere\"\n");
    stage::use_staged_disc(&path, &extracted, &|_| {}).unwrap();
    assert_eq!(fs::read_to_string(&path).unwrap(), "dvd_root = \"D:/elsewhere\"\n");
}

#[test]
fn a_moved_folder_is_configured_again() {
    let temp = Folder::new();
    let ws = temp.kit();
    temp.put(&format!("App/kit/{BUILD}/build.ninja"), "");
    temp.put("App/kit/build/generated/build_shards/shards.cmake", "");
    temp.put("App/kit/build/generated/data_sections_init.cpp", "");
    let done = |id| steps(&ws).iter().find(|s| s.id == id).unwrap().done;
    let cache = |home: &str| temp.put(&format!("App/kit/{BUILD}/CMakeCache.txt"), &format!("CMAKE_HOME_DIRECTORY:INTERNAL={home}\n"));
    cache(&ws.cmake_path("src/runtime"));
    assert!(done("configure") && done("shards"));
    cache("D:/old/kit/src/runtime");
    assert!(!done("configure") && !done("shards"));
}

#[test]
fn the_launcher_says_what_is_missing() {
    let temp = Folder::new();
    let ws = temp.kit();
    assert!(launcher::problem(&ws).unwrap().contains("not built"));
    temp.put(&format!("App/ViiSportsResort/{GAME_EXE}"), "");
    assert!(launcher::problem(&ws).unwrap().contains("disc"));
    temp.put("App/ViiSportsResort/disc/sys/fst.bin", "");
    assert!(launcher::problem(&ws).unwrap().contains("font_western.bin"));
    install_fonts(&ws, &[temp.put("a/font_western.bin", "x"), temp.put("a/FONT_JAPANESE.BIN", "x")]).unwrap();
    // Without Wine, that is what is missing where the game is not a program of the system.
    let expect = |text: &str| assert!(launcher::problem(&ws).is_none_or(|p| p.contains(text) || !viisports_core::native::NATIVE && p.contains("Wine")), "{text}");
    assert!(launcher::problem(&ws).is_some());
    expect("Mii");
    Miis { ws: &ws, quest: false }.quick("Me", false, 0).unwrap();
    expect("nothing");
}

fn install_from_server(good_hash: bool) {
    let mut archive = std::io::Cursor::new(Vec::new());
    let mut zip = zip::ZipWriter::new(&mut archive);
    zip.start_file("thing-1.0/bin/thing.exe", zip::write::SimpleFileOptions::default()).unwrap();
    zip.write_all(b"tool").unwrap();
    zip.finish().unwrap();
    let bytes = archive.into_inner();

    let server = TcpListener::bind("127.0.0.1:0").unwrap();
    let url = format!("http://{}/thing.zip", server.local_addr().unwrap());
    let body = bytes.clone();
    let serve = std::thread::spawn(move || {
        let (mut client, _) = server.accept().unwrap();
        let _ = client.read(&mut [0; 4096]).unwrap();
        write!(client, "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len()).unwrap();
        client.write_all(&body).unwrap();
    });

    let temp = Folder::new();
    let ws = temp.kit();
    let expected = temp.at("expected.zip");
    fs::write(&expected, &bytes).unwrap();
    let sha256 = if good_hash { tools::sha256_file(&expected).unwrap() } else { "0".repeat(64) };
    let tool = BuildTool { name: "Thing", url, size: bytes.len() as u64, sha256, proof: "tools/thing/bin/thing.exe",
        folder: Some("tools/thing"), inner: "thing-1.0" };
    let result = tools::install(&ws, vec![tool.clone()], &|_| {}, &Cancel::default());
    assert_eq!(result.is_ok(), good_hash, "{result:?}");
    assert_eq!(tools::missing(&ws, vec![tool]).is_empty(), good_hash);
    if good_hash {
        assert_eq!(fs::read_to_string(ws.at("tools/thing/bin/thing.exe")).unwrap(), "tool");
    }
    assert_eq!(fs::read_dir(ws.at("tools/downloads")).unwrap().count(), 0);
    serve.join().unwrap();
}

#[test]
fn tools_are_downloaded_checked_and_unpacked() {
    install_from_server(true);
}

#[test]
fn a_tool_with_another_hash_is_refused() {
    install_from_server(false);
}

fn shell(line: &str) -> (PathBuf, Vec<std::ffi::OsString>) {
    if cfg!(windows) { ("cmd.exe".into(), vec!["/c".into(), line.into()]) } else { ("sh".into(), vec!["-c".into(), line.into()]) }
}

#[test]
fn output_and_exit_code_of_a_program_are_passed_on() {
    let (program, args) = shell(if cfg!(windows) { "echo out& echo err 1>&2& exit 3" } else { "echo out; echo err >&2; exit 3" });
    let lines = RefCell::new(Vec::new());
    let code = process::run(&program, &args, &std::env::temp_dir(), &[], &|l| lines.borrow_mut().push(l.trim().to_owned()), &Cancel::default()).unwrap();
    let mut lines = lines.into_inner();
    lines.sort();
    assert_eq!((code, lines), (3, vec!["err".to_owned(), "out".to_owned()]));
}

#[test]
fn cancelling_ends_a_program_and_its_children() {
    let (program, args) = shell(if cfg!(windows) { "ping -n 60 127.0.0.1" } else { "sleep 60; true" });
    let cancel = Cancel::default();
    let other = cancel.clone();
    std::thread::spawn(move || { std::thread::sleep(std::time::Duration::from_millis(500)); other.cancel() });
    let start = std::time::Instant::now();
    let error = process::run(&program, &args, &std::env::temp_dir(), &[], &|_| {}, &cancel).unwrap_err();
    assert!(error.is::<Cancelled>());
    assert!(start.elapsed().as_secs() < 10);
}

#[test]
fn a_package_is_unpacked_without_its_top_folder_and_never_outside() {
    let temp = Folder::new();
    let pack = |path: &str| {
        let mut header = tar::Header::new_gnu();
        header.as_gnu_mut().unwrap().name[..path.len()].copy_from_slice(path.as_bytes()); // set_path refuses ".."
        header.set_size(2);
        header.set_entry_type(tar::EntryType::Regular);
        header.set_cksum();
        let mut tar = tar::Builder::new(flate2::write::GzEncoder::new(Vec::new(), Default::default()));
        tar.append(&header, &b"hi"[..]).unwrap();
        tar.into_inner().unwrap().finish().unwrap()
    };
    let into = temp.at("a/b/pkg");
    editor::unpack_package(&pack("package/src/x.js"), &into, &Cancel::default()).unwrap();
    assert_eq!(fs::read_to_string(into.join("src/x.js")).unwrap(), "hi");
    assert!(editor::unpack_package(&pack("package/../../out.js"), &into, &Cancel::default()).is_err());
    assert!(!temp.at("a/out.js").exists());
}

/// A zip with this text as thing-1.0/bin/thing.exe, and where to get it.
fn tool_version(text: &str, proof: &'static str, folder: &'static str) -> (BuildTool, std::thread::JoinHandle<()>) {
    let mut zip = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    let inside = proof.strip_prefix(folder).unwrap();
    zip.start_file(format!("thing-1.0{inside}"), zip::write::SimpleFileOptions::default()).unwrap();
    zip.write_all(text.as_bytes()).unwrap();
    let body = zip.finish().unwrap().into_inner();
    let server = TcpListener::bind("127.0.0.1:0").unwrap();
    let tool = BuildTool { name: "Thing", url: format!("http://{}/{text}.zip", server.local_addr().unwrap()), size: body.len() as u64,
        sha256: format!("{:x}", <sha2::Sha256 as sha2::Digest>::digest(&body)), proof, folder: Some(folder), inner: "thing-1.0" };
    let thread = std::thread::spawn(move || {
        let (mut client, _) = server.accept().unwrap();
        let _ = client.read(&mut [0; 4096]).unwrap();
        write!(client, "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len()).unwrap();
        client.write_all(&body).unwrap();
    });
    (tool, thread)
}

#[test]
fn a_tool_is_downloaded_again_only_in_another_version() {
    for (proof, folder, compiler) in [("tools/portable-tools/thing/bin/thing.exe", "tools/portable-tools/thing", false),
        ("tools/portable-tools/llvm-mingw/bin/clang.exe", "tools/portable-tools/llvm-mingw", true)] {
        let temp = Folder::new();
        let ws = temp.kit();
        let made = temp.put(&format!("App/kit/{BUILD}/a.obj"), "");
        let install = |tool: &BuildTool| tools::install(&ws, vec![tool.clone()], &|_| {}, &Cancel::default());
        let (first, server) = tool_version("one", proof, folder);
        install(&first).unwrap();
        server.join().unwrap();
        temp.put("App/kit/tools/portable-tools/other", "");
        // Nothing listens there any more, so a second download would fail.
        install(&first).unwrap();
        assert!(tools::missing(&ws, vec![first.clone()]).is_empty() && made.is_file());

        let (second, server) = tool_version("two", proof, folder);
        // A download that fails leaves the old one.
        let broken = BuildTool { url: "http://127.0.0.1:1/x.zip".into(), ..second.clone() };
        assert!(install(&broken).is_err());
        assert_eq!(fs::read_to_string(ws.at(proof)).unwrap(), "one");
        assert_eq!(tools::missing(&ws, vec![second.clone()]).len(), 1);
        install(&second).unwrap();
        server.join().unwrap();
        assert_eq!(fs::read_to_string(ws.at(proof)).unwrap(), "two");
        assert!(tools::missing(&ws, vec![second]).is_empty() && !ws.at(folder).with_extension("old").exists());
        assert_eq!(made.is_file(), !compiler, "another compiler compiles everything again");
    }
    // One without a record is kept.
    let temp = Folder::new();
    let ws = temp.kit();
    temp.put("App/kit/tools/x.exe", "");
    let (tool, _) = tool_version("x", "tools/x.exe", "tools");
    assert!(tools::missing(&ws, vec![tool]).is_empty());
}

#[test]
fn steps_run_again_only_if_what_they_depend_on_changed() {
    let temp = Folder::new();
    let ws = temp.kit();
    let done = |id| steps(&ws).iter().find(|s| s.id == id).unwrap().done;
    temp.put(&format!("App/kit/{BUILD}/build.ninja"), "");
    temp.put(&format!("App/kit/{BUILD}/CMakeCache.txt"), &format!("CMAKE_HOME_DIRECTORY:INTERNAL={}\n", ws.cmake_path("src/runtime")));
    assert!(done("configure"));
    temp.put(&format!("App/kit/{BUILD}/builder-setup.txt"), "other options");
    assert!(!done("configure"));

    temp.put("App/kit/build/extracted/text_us/EN/Message/message.carc", "x");
    assert!(done("us-text"));
    // With the American original kept, newer hints go in without the disc.
    temp.put("App/kit/build/builder/us-message.carc", "x");
    assert!(!done("us-text"));
    temp.put("App/kit/build/builder/us-text.txt", &viisports_core::us_text::revision());
    assert!(done("us-text"));
}
