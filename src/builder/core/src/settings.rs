//! The game settings that the launcher offers. The names, defaults and limits are those of
//! src/runtime/include/runtime_config.h: keep the two in step.
use crate::config::GameConfig;
use anyhow::{bail, Context, Result};
use std::collections::BTreeMap;

enum Kind {
    Bool,
    /// Whole numbers.
    Number(fn(u32) -> bool),
    /// A share, shown and set in percent and kept as a fraction.
    Percent(u32, u32),
    Text(&'static [&'static str]),
}
use Kind::*;

struct Setting {
    id: &'static str,
    section: &'static str,
    key: &'static str,
    /// What the game uses when the key is missing.
    fallback: &'static str,
    kind: Kind,
}

const SETTINGS: [Setting; 10] = [
    Setting { id: "interpolation", section: "vr", key: "frame_interpolation_fps", fallback: "1", kind: Number(|v| matches!(v, 0 | 1 | 72 | 80 | 90 | 120)) },
    Setting { id: "refreshRate", section: "vr", key: "refresh_rate", fallback: "0", kind: Number(|v| v == 0 || (50..=240).contains(&v)) },
    Setting { id: "renderScale", section: "vr", key: "render_scale", fallback: "100", kind: Percent(25, 200) },
    Setting { id: "mirrorView", section: "vr", key: "mirror_view", fallback: "left", kind: Text(&["left", "right", "both", "normal", "none"]) },
    Setting { id: "recording", section: "vr", key: "recording_mode", fallback: "false", kind: Bool },
    Setting { id: "recordingSteady", section: "vr", key: "recording_steady", fallback: "false", kind: Bool },
    Setting { id: "showFps", section: "video", key: "show_fps", fallback: "false", kind: Bool },
    Setting { id: "volume", section: "audio", key: "volume", fallback: "100", kind: Percent(0, 100) },
    Setting { id: "muted", section: "audio", key: "muted", fallback: "false", kind: Bool },
    Setting { id: "usText", section: "game", key: "us_text", fallback: "true", kind: Bool },
];

impl Setting {
    /// From the file to the page. None if the game would not take the value either.
    fn shown(&self, raw: &str) -> Option<String> {
        match self.kind {
            Percent(low, high) => {
                let percent = (raw.parse::<f64>().ok()? * 100.0).round();
                (percent >= low.into() && percent <= high.into()).then(|| format!("{percent}"))
            }
            _ => self.toml(raw).map(|_| raw.to_owned()),
        }
    }

    /// From the page to the file. None if the value is not allowed.
    fn toml(&self, value: &str) -> Option<String> {
        match self.kind {
            Bool => matches!(value, "true" | "false").then(|| value.to_owned()),
            Number(allowed) => value.parse().ok().filter(|v| allowed(*v)).map(|v| v.to_string()),
            Percent(low, high) => value.parse().ok().filter(|v| (low..=high).contains(v)).map(|v| format!("{:.2}", f64::from(v) / 100.0)),
            Text(allowed) => allowed.contains(&value).then(|| format!("\"{value}\"")),
        }
    }
}

/// Every setting as text, by its name on the page.
pub fn read(config: &GameConfig) -> BTreeMap<&'static str, String> {
    SETTINGS.iter().map(|s| {
        // The game may be writing the file at this moment; the page asks again soon.
        let value = config.get(s.section, s.key).ok().flatten().and_then(|raw| s.shown(&raw));
        (s.id, value.unwrap_or_else(|| s.fallback.to_owned()))
    }).collect()
}

pub fn set(config: &GameConfig, id: &str, value: &str) -> Result<()> {
    let setting = SETTINGS.iter().find(|s| s.id == id).with_context(|| format!("Unknown setting {id}"))?;
    // The game fills in a missing file, but not one with a single line in it.
    if !config.exists() {
        bail!("Start the game once first: it makes its settings file.");
    }
    let Some(toml) = setting.toml(value) else { bail!("{value} is not possible for {id}") };
    config.set(setting.section, setting.key, &toml)
}
