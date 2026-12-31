//! Adds a plain starter Mii (like the Miis page's New Mii) and prints whether the builder can now start the game.
//! cargo run --release --example add_mii -p viisports-core -- <kit> <name> [male|female] [colour 0-11]
use viisports_core::miis::Miis;
use viisports_core::Workspace;

fn main() -> anyhow::Result<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let ws = Workspace::new(args.first().expect("kit folder"))?;
    let miis = Miis { ws: &ws, quest: false };
    if args.get(1).is_some_and(|a| a != "--status") {
        let female = args.get(2).is_some_and(|s| s == "female");
        let color = args.get(3).and_then(|s| s.parse::<i64>().ok()).unwrap_or(5);
        let list = miis.quick(args.get(1).map(String::as_str).unwrap_or("Cris"), female, color)?;
        println!("miis={}", list.miis.len());
    }
    let db = viisports_core::mii_db::MiiDatabase::load(&ws.mii_database()?)?;
    println!("own_mii={}", db.has_own_mii());
    println!("play_problem={:?}", viisports_core::launcher::problem(&ws));
    Ok(())
}
