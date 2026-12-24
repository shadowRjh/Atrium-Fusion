use super::*;
use discovery::{Row, LIMIT};
use std::sync::RwLock;
pub static LIVE: RwLock<Vec<Row>> = RwLock::new(Vec::new());
pub static FAILED: AtomicBool = AtomicBool::new(false);
pub static FORCE: AtomicBool = AtomicBool::new(true);
pub static CHANGE: AtomicU64 = AtomicU64::new(0);
#[repr(C)]
#[derive(Default)]
pub struct DeviceInfo {
    id: u64,
    kind: u32,
    code: u32,
    dpi: u32,
    writable: u32,
    stages: [u32; 8],
    name: [u16; 32],
    transport: [u16; 32],
    provider: [u16; 32],
}
fn copy(text: &str, out: &mut [u16]) {
    let mut i = 0;
    for ch in text.chars() {
        if i + ch.len_utf16() >= out.len() {
            break;
        }
        i += ch.encode_utf16(&mut out[i..]).len();
    }
}
fn expired() -> bool {
    now().wrapping_sub(STAMPED.load(Ordering::Acquire)) & 0x00ff_ffff
        > INTERVAL.load(Ordering::Acquire) + 30
}
static STAMPED: AtomicU32 = AtomicU32::new(0);
/// # Safety
/// Host must allocate at least cap properly aligned DeviceInfo records.
#[no_mangle]
pub unsafe extern "C" fn fusion_snapshot(out: *mut DeviceInfo, cap: u32) -> u32 {
    if out.is_null() {
        return 0;
    }
    let rows = LIVE.read().unwrap_or_else(|e| e.into_inner());
    let n = (cap as usize).min(rows.len()).min(LIMIT);
    let stale = expired();
    for (i, r) in rows.iter().take(n).enumerate() {
        let mut value = DeviceInfo {
            id: r.id,
            kind: r.kind,
            ..Default::default()
        };
        if !stale {
            value.code = u32::from(r.code);
            value.dpi = r.dpi;
            value.writable = u32::from(r.writable);
        }
        copy(&r.name, &mut value.name);
        copy(&r.transport, &mut value.transport);
        copy(&r.provider, &mut value.provider);
        for (dest, src) in value.stages.iter_mut().zip(&r.stages) {
            *dest = *src
        }
        unsafe { out.add(i).write(value) }
    }
    n as u32
}
#[no_mangle]
pub extern "C" fn fusion_level(i: u32) -> u32 {
    if expired() {
        return 0;
    }
    LIVE.read()
        .unwrap_or_else(|e| e.into_inner())
        .get(i as usize)
        .map_or(0, |r| r.code.into())
}
#[no_mangle]
pub extern "C" fn fusion_dpi() -> u32 {
    if expired() {
        return 0;
    }
    LIVE.read()
        .unwrap_or_else(|e| e.into_inner())
        .iter()
        .find(|r| r.writable)
        .map_or(0, |r| r.dpi)
}
#[no_mangle]
pub extern "C" fn fusion_control_dpi(id: u64, target: u32, expected: u32) -> u32 {
    if PAUSED.load(Ordering::Acquire) {
        return 5 << 16;
    }
    let Ok(_guard) = MOUSE_IO.try_lock() else {
        return 5 << 16;
    };
    let Some(row) = LIVE
        .read()
        .unwrap_or_else(|e| e.into_inner())
        .iter()
        .find(|r| r.id == id && r.kind == 0 && r.writable)
        .cloned()
    else {
        return 1 << 16;
    };
    if expired() || (target != 0 && (expected == 0 || row.dpi != expected)) {
        return 2 << 16;
    }
    if target != 0 && !(50..=25600).contains(&target) {
        return 3 << 16;
    }
    let result = if row.native {
        child_result(&[
            "--fusion-dpi-worker",
            &target.to_string(),
            &expected.to_string(),
            &id.to_string(),
        ])
        .filter(|r| r >> 24 == DPI_REPLY >> 24)
        .map(|r| (r & 0xffffff) as u32)
    } else {
        discovery::change(row, target, expected)
    }
    .unwrap_or(1 << 16);
    let actual = result & 65535;
    if (50..=25600).contains(&actual) {
        if let Some(r) = LIVE
            .write()
            .unwrap_or_else(|e| e.into_inner())
            .iter_mut()
            .find(|v| v.id == id)
        {
            r.dpi = actual
        }
    }
    result
}
pub fn publish(rows: Vec<Row>, failed: bool, time: u64) {
    STAMPED.store(now(), Ordering::Release);
    *LIVE.write().unwrap_or_else(|e| e.into_inner()) = rows;
    FAILED.store(failed, Ordering::Release);
    COMPLETED.store(time, Ordering::Release);
}
#[no_mangle]
pub extern "C" fn fusion_inventory() -> i32 {
    use std::io::Write;
    let mut stdout = std::io::stdout().lock();
    if writeln!(stdout, "{}", hardware::inventory(true)).is_ok() && stdout.flush().is_ok() {
        0
    } else {
        1
    }
}
#[no_mangle]
pub extern "C" fn fusion_changed() {
    CHANGE.fetch_add(1, Ordering::AcqRel);
    fusion_refresh();
}
pub fn diagnose() {
    let (rows, failed) = discovery::Scanner::default().scan(true);
    println!("devices={} reader_error={failed}", rows.len());
    for r in rows {
        println!(
            "{} [{} · {}] {} dpi={} writable={}",
            r.name,
            r.provider,
            r.transport,
            if r.code == 0 {
                "unknown".into()
            } else {
                format!("{}%", (r.code & 127) - 1)
            },
            r.dpi,
            r.writable
        )
    }
}
