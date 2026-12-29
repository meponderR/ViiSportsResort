//! What the game is on this system. Windows and Linux get a program of their own; macOS, which the game does not
//! support, makes the Windows one, for Wine.
use crate::process::find_on_path;
use std::path::Path;

pub const LINUX: bool = cfg!(target_os = "linux");
/// The game made here runs here.
pub const NATIVE: bool = cfg!(windows) || LINUX;

pub const GAME_EXE: &str = if LINUX { "ViiSportsResort" } else { "ViiSportsResort.exe" };
/// Where the game is compiled.
pub const BUILD: &str = if LINUX { "build/linux-vulkan" } else { "build/win-vulkan" };
pub const DAWN: &str = if !LINUX {
    "tools/dawn-vulkan"
} else if cfg!(target_arch = "aarch64") {
    "tools/dawn-linux-aarch64"
} else {
    "tools/dawn-linux-x86_64"
};

/// The compiler comes with the builder's tools, but the C and C++ libraries and the headers for windows and sound are
/// the system's. A file that shows each is there, and its package for apt, dnf and pacman.
#[rustfmt::skip]
const DEVELOPMENT: [(&str, [&str; 3]); 16] = [
    ("X11/Xlib.h", ["libx11-dev", "libX11-devel", "libx11"]),
    ("X11/extensions/Xext.h", ["libxext-dev", "libXext-devel", "libxext"]),
    ("X11/extensions/Xrandr.h", ["libxrandr-dev", "libXrandr-devel", "libxrandr"]),
    ("X11/Xcursor/Xcursor.h", ["libxcursor-dev", "libXcursor-devel", "libxcursor"]),
    ("X11/extensions/XInput2.h", ["libxi-dev", "libXi-devel", "libxi"]),
    ("X11/extensions/Xfixes.h", ["libxfixes-dev", "libXfixes-devel", "libxfixes"]),
    ("X11/extensions/scrnsaver.h", ["libxss-dev", "libXScrnSaver-devel", "libxss"]),
    ("X11/extensions/XTest.h", ["libxtst-dev", "libXtst-devel", "libxtst"]),
    ("wayland-client.h", ["libwayland-dev", "wayland-devel", "wayland"]),
    ("xkbcommon/xkbcommon.h", ["libxkbcommon-dev", "libxkbcommon-devel", "libxkbcommon"]),
    ("EGL/egl.h", ["libegl-dev", "libglvnd-devel", "libglvnd"]),
    ("GL/glx.h", ["libgl-dev", "libglvnd-devel", "libglvnd"]),
    ("pulse/pulseaudio.h", ["libpulse-dev", "pulseaudio-libs-devel", "libpulse"]),
    ("alsa/asoundlib.h", ["libasound2-dev", "alsa-lib-devel", "alsa-lib"]),
    ("dbus-1.0/dbus/dbus.h", ["libdbus-1-dev", "dbus-devel", "dbus"]),
    ("libudev.h", ["libudev-dev", "systemd-devel", "systemd-libs"]),
];
const MANAGERS: [(&str, &str); 3] = [("apt-get", "sudo apt install"), ("dnf", "sudo dnf install"), ("pacman", "sudo pacman -S")];

/// The packages that compiling the game on Linux still needs, or how to install them if this knows the system.
pub fn missing_packages() -> Option<String> {
    let folders = ["/usr/include".to_owned(), format!("/usr/include/{}-linux-gnu", std::env::consts::ARCH)];
    let manager = MANAGERS.iter().position(|(program, _)| find_on_path(program).is_some());
    let name = |names: [&'static str; 3]| names[manager.unwrap_or(0)];
    let mut missing = Vec::new();
    if find_on_path("g++").is_none() {
        missing.push(name(["g++", "gcc-c++", "gcc"]));
    }
    if find_on_path("pkg-config").is_none() {
        missing.push(name(["pkg-config", "pkgconf-pkg-config", "pkgconf"]));
    }
    missing.extend(DEVELOPMENT.iter().filter(|(file, _)| !folders.iter().any(|f| Path::new(f).join(file).is_file())).map(|(_, names)| name(*names)));
    missing.dedup();
    (!missing.is_empty()).then(|| format!("{} {}", manager.map_or("Install the packages", |m| MANAGERS[m].1), missing.join(" ")))
}
