use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::Path;

// Eight UTC day slots cover a complete rolling seven-day window. Encoded zero
// means "no sample", while an actual 0% is encoded as 1.
pub fn append(dir: &Path, time: u64, levels: [u8; 4]) -> io::Result<()> {
    fs::create_dir_all(dir)?;
    let day = time / 86400;
    let file = dir.join(format!("day-{}.csv", day % 8));
    let previous = match fs::metadata(&file) {
        Ok(m) => m,
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            return write(dir, time, levels, false);
        }
        Err(e) => return Err(e),
    };
    let modified = previous
        .modified()?
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default();
    write(
        dir,
        time,
        levels,
        modified.as_secs() / 86400 != day || previous.len() > 256 * 1024,
    )
}

fn write(dir: &Path, time: u64, levels: [u8; 4], reset: bool) -> io::Result<()> {
    let file = dir.join(format!("day-{}.csv", time / 86400 % 8));
    let mut f = OpenOptions::new()
        .write(true)
        .create(true)
        .append(!reset)
        .truncate(reset)
        .open(file)?;
    let [a, b, c, d] = levels;
    f.write_all(format!("{time},{a},{b},{c},{d}\n").as_bytes())
}

#[test]
fn history_round_trip() {
    let dir = std::env::temp_dir().join(format!("atrium-history-test-{}", std::process::id()));
    let t = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_secs();
    let f = dir.join(format!("day-{}.csv", t / 86400 % 8));
    append(&dir, t, [0, 1, 101, 229]).unwrap();
    append(&dir, t, [1, 2, 3, 4]).unwrap();
    assert_eq!(
        fs::read_to_string(&f).unwrap(),
        format!("{t},0,1,101,229\n{t},1,2,3,4\n")
    );
    fs::remove_file(f).unwrap();
    fs::remove_dir(dir).unwrap();
}
