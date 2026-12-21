use atrium_fusion::*;
fn main() {
    let args: Vec<_> = std::env::args().collect();
    if args.get(1).is_some_and(|s| s == "--fusion-probe") {
        std::process::exit(fusion_child(args[2].parse().unwrap_or(100)));
    }
    inspect();
    for (i, name) in NAMES.iter().enumerate() {
        match poll(i) {
            Some(code) => println!(
                "{name}: {}% {}",
                (code & 127) - 1,
                if code & 128 != 0 { "charging" } else { "" }
            ),
            None => println!("{name}: offline or unverified"),
        }
    }
}
