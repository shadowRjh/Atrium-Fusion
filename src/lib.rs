mod audio;
mod dawn;
mod hardware;
mod history;
use std::os::windows::ffi::OsStringExt;
use std::sync::atomic::AtomicU64;
static HISTORY: OnceLock<std::path::PathBuf> = OnceLock::new();
static COMPLETED: AtomicU64 = AtomicU64::new(0);
// A manual DPI sync can wake the mouse before the next battery poll.
// Keep its timestamp separate so it never revives an old battery reading.
static MOUSE_DPI: AtomicU64 = AtomicU64::new(0);
fn remember_dpi(value: u32) {
    MOUSE_DPI.store(
        (u64::from(now()) << 16) | u64::from(value),
        Ordering::Release,
    );
}
static MOUSE_IO: std::sync::Mutex<()> = std::sync::Mutex::new(());
const DPI_REPLY: i32 = 0x4d00_0000;
#[no_mangle]
pub extern "C" fn fusion_dpi_child(target: u32, expected: u32) -> i32 {
    if target != 0 && (!(50..=25600).contains(&target) || !(50..=25600).contains(&expected)) {
        return 0;
    }
    if thread::Builder::new()
        .stack_size(64 * 1024)
        .spawn(|| {
            thread::sleep(Duration::from_millis(2300));
            std::process::exit(0);
        })
        .is_err()
    {
        return 0;
    }
    match hardware::mouse_control(target as u16, expected as u16) {
        Some((status, value)) => DPI_REPLY | ((status as i32) << 16) | i32::from(value),
        None => 0,
    }
}
// A stale click, invalid value or timeout must not appear as a successful write.
// 0 success, 1 unavailable, 2 stale, 3 unsupported, 4 no confirmation, 5 busy.
#[no_mangle]
pub extern "C" fn fusion_control_dpi(target: u32, expected: u32) -> u32 {
    if PAUSED.load(Ordering::Acquire) {
        return 5 << 16;
    }
    let Ok(_guard) = MOUSE_IO.try_lock() else {
        return 5 << 16;
    };
    if target != 0 && (expected == 0 || expected != fusion_dpi()) {
        return (2 << 16) | fusion_dpi();
    }
    if target > 25600 || (target != 0 && target < 50) {
        return 3 << 16;
    }
    let Some(code) = child_result(&[
        "--fusion-dpi-worker",
        &target.to_string(),
        &expected.to_string(),
    ]) else {
        return 1 << 16;
    };
    if code >> 24 != DPI_REPLY >> 24 {
        return 1 << 16;
    }
    let value = (code & 65535) as u32;
    if (50..=25600).contains(&value) || value == 0 {
        remember_dpi(value);
    }
    (code & 0xffffff) as u32
}
#[no_mangle]
pub extern "C" fn fusion_dpi() -> u32 {
    let packed = MOUSE_DPI.load(Ordering::Acquire);
    if now().wrapping_sub((packed >> 16) as u32) & 0x00ff_ffff
        > INTERVAL.load(Ordering::Acquire) + 30
    {
        0
    } else {
        (packed & 65535) as u32
    }
}
static KEEP_HISTORY: AtomicBool = AtomicBool::new(true);
#[no_mangle]
pub extern "C" fn fusion_keep_history(keep: i32) {
    KEEP_HISTORY.store(keep != 0, Ordering::Release);
    if keep == 0 {
        HISTORY_FAILED.store(false, Ordering::Release);
    }
}
static HISTORY_FAILED: AtomicBool = AtomicBool::new(false);
static INTERVAL: AtomicU32 = AtomicU32::new(60);
static INIT: std::sync::Mutex<()> = std::sync::Mutex::new(());

/// # Safety
/// The native host owns a readable UTF-16 buffer of len characters for this call.
#[no_mangle]
pub unsafe extern "C" fn fusion_history(path: *const u16, len: usize) {
    if !path.is_null() && (1..=32767).contains(&len) {
        let base = std::ffi::OsString::from_wide(unsafe { std::slice::from_raw_parts(path, len) });
        let _ = HISTORY.set(std::path::PathBuf::from(base).join("PeripheralHistory"));
    }
}
#[no_mangle]
pub extern "C" fn fusion_interval(seconds: u32) {
    let seconds = seconds.clamp(30, 300);
    if INTERVAL.swap(seconds, Ordering::AcqRel) != seconds {
        if let Some(t) = START.get() {
            t.unpark();
        }
    }
}
#[no_mangle]
pub extern "C" fn fusion_completed() -> u64 {
    COMPLETED.load(Ordering::Acquire)
}
#[no_mangle]
pub extern "C" fn fusion_status() -> u32 {
    u32::from(BUSY.load(Ordering::Acquire))
        | (u32::from(PAUSED.load(Ordering::Acquire)) << 1)
        | (u32::from(HISTORY_FAILED.load(Ordering::Acquire)) << 2)
}
mod protocol;
pub use hardware::inspect;
use std::os::windows::process::CommandExt;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::OnceLock;
use std::thread;
use std::time::{Duration, Instant};
pub const NAMES: [&str; 4] = ["G502 X", "NUT75", "Alpha Pro", "BIGBIG WON"];
static LAST: [AtomicU32; 4] = [const { AtomicU32::new(0) }; 4];
static START: OnceLock<thread::Thread> = OnceLock::new();
static PAUSED: AtomicBool = AtomicBool::new(false);
static BUSY: AtomicBool = AtomicBool::new(false);
static STAMP: OnceLock<Instant> = OnceLock::new();
fn now() -> u32 {
    (STAMP.get_or_init(Instant::now).elapsed().as_secs() as u32) & 0x00ffffff
}

#[no_mangle]
pub extern "C" fn fusion_child(index: u32) -> i32 {
    // Bound a device call even if the user closes the panel during the read.
    if thread::Builder::new()
        .stack_size(64 * 1024)
        .spawn(|| {
            thread::sleep(Duration::from_millis(2500));
            std::process::exit(0);
        })
        .is_err()
    {
        return 0;
    }
    match hardware::probe(index as usize) {
        Some((reading, dpi)) => {
            0x5a00_0001
                + (i32::from(dpi) << 8)
                + i32::from(reading.percent)
                + if reading.charging == Some(true) {
                    128
                } else {
                    0
                }
        }
        None => 0,
    }
}
fn decode_exit(code: i32) -> Option<(u8, u16)> {
    let result = code as u8;
    let dpi = (code >> 8) as u16;
    (code >> 24 == 0x5a
        && (dpi == 0 || (50..=25600).contains(&dpi))
        && (1..=101).contains(&(result & 127)))
    .then_some((result, dpi))
}
#[cfg(test)]
#[test]
fn child_errors_are_never_battery_levels() {
    for code in [0, 1, 101, -1, i32::MIN, 0x5a00, 0x5a7f] {
        assert_eq!(decode_exit(code), None);
    }
    assert_eq!(decode_exit(0x5a00_0001), Some((1, 0)));
    assert_eq!(decode_exit(0x5a00_00e5), Some((229, 0)));
    assert_eq!(decode_exit(0x5a03_2048), Some((72, 800)));
    assert_eq!(decode_exit(0x5a00_007f), None);
}
pub fn poll(index: usize) -> Option<u8> {
    poll_device(index).map(|r| r.0)
}
fn poll_device(index: usize) -> Option<(u8, u16)> {
    decode_exit(child_result(&["--fusion-probe", &index.to_string()])?)
}
fn child_result(args: &[&str]) -> Option<i32> {
    let mut child = Command::new(std::env::current_exe().ok()?)
        .args(args)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(if cfg!(debug_assertions) {
            Stdio::inherit()
        } else {
            Stdio::null()
        })
        .creation_flags(0x08000000)
        .spawn()
        .ok()?;
    let deadline = Instant::now() + Duration::from_millis(2000);
    loop {
        match child.try_wait() {
            Ok(Some(s)) => {
                return s.code();
            }
            Ok(None) if Instant::now() < deadline => thread::sleep(Duration::from_millis(30)),
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
        }
    }
}
#[no_mangle]
pub extern "C" fn fusion_pause(paused: i32) {
    if PAUSED.swap(paused != 0, Ordering::AcqRel) && paused == 0 {
        fusion_refresh();
    }
}
#[no_mangle]
pub extern "C" fn fusion_refresh() {
    if PAUSED.load(Ordering::Acquire) {
        return;
    }
    let _init = INIT.lock().unwrap_or_else(|e| e.into_inner());
    if BUSY.load(Ordering::Acquire) {
        return;
    }
    if let Some(t) = START.get() {
        t.unpark();
        return;
    }
    if let Ok(handle) = thread::Builder::new().name("battery".into()).spawn(|| {
        let mut last_record = 0u64;
        let mut previous = [0u8; 4];
        'sample: loop {
            if PAUSED.load(Ordering::Acquire) {
                thread::park_timeout(Duration::from_secs(60));
                continue;
            }
            BUSY.store(true, Ordering::Release);
            let mouse = {
                let _guard = MOUSE_IO.lock().unwrap_or_else(|e| e.into_inner());
                let (mouse, dpi) = poll_device(0).unwrap_or_default();
                remember_dpi(u32::from(dpi));
                mouse
            };
            // A game can start while a device probe is in flight. Finish that
            // request, skip the others, and never publish a partial snapshot.
            let mut readings = [mouse, 0, 0, 0];
            for (index, level) in readings.iter_mut().enumerate().skip(1) {
                if PAUSED.load(Ordering::Acquire) {
                    BUSY.store(false, Ordering::Release);
                    continue 'sample;
                }
                *level = poll(index).unwrap_or(0);
            }
            if PAUSED.load(Ordering::Acquire) {
                BUSY.store(false, Ordering::Release);
                continue;
            }
            let stamp = now() << 8;
            let time = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap_or_default()
                .as_millis() as u64;
            if let Some(dir) = HISTORY
                .get()
                .filter(|_| KEEP_HISTORY.load(Ordering::Acquire))
            {
                if readings != previous || time.abs_diff(last_record) >= 30000 {
                    let failed = history::append(dir, time / 1000, readings).is_err();
                    HISTORY_FAILED.store(failed, Ordering::Release);
                    if !failed {
                        last_record = time;
                        previous = readings;
                    }
                }
            }
            for (cell, code) in LAST.iter().zip(readings) {
                cell.store(stamp | u32::from(code), Ordering::Release);
            }
            COMPLETED.store(time, Ordering::Release);
            BUSY.store(false, Ordering::Release);
            thread::park_timeout(Duration::from_secs(u64::from(
                INTERVAL.load(Ordering::Acquire),
            )));
        }
    }) {
        let _ = START.set(handle.thread().clone());
    }
}
#[no_mangle]
pub extern "C" fn fusion_level(index: u32) -> u32 {
    let Some(entry) = LAST.get(index as usize) else {
        return 0;
    };
    let value = entry.load(Ordering::Acquire);
    if (now().wrapping_sub(value >> 8) & 0x00ff_ffff) > INTERVAL.load(Ordering::Acquire) + 30 {
        0
    } else {
        value & 255
    }
}
