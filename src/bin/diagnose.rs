use atrium_fusion::*;
fn main() {
    let args: Vec<String> = std::env::args().collect();
    match args.get(1).map(String::as_str) {
        Some("--fusion-probe") => std::process::exit(fusion_child(args[2].parse().unwrap_or(100))),
        Some("--fusion-inventory") => std::process::exit(fusion_inventory()),
        _ => diagnose(),
    }
}
