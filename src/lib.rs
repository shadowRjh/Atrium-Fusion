mod audio;
mod dawn;
mod hardware;
mod history;
use std::os::windows::ffi::OsStringExt;
use std::sync::atomic::AtomicU64;
static HISTORY: OnceLock<std::path::PathBuf> = OnceLock::new();
static COMPLETED: AtomicU64 = AtomicU64::new(0);
mod discovery;
mod snapshot;
pub use snapshot::*;
static MOUSE_IO: std::sync::Mutex<()> = std::sync::Mutex::new(());
const DPI_REPLY: i32 = 0x4d00_0000;
#[no_mangle]
pub extern "C" fn fusion_dpi_child(target: u32, expected: u32, identity: u64) -> i32 {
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
    if !discovery::native_target(identity) {
        return 0;
    }
    match hardware::mouse_control(target as u16, expected as u16) {
        Some((status, value)) => DPI_REPLY | ((status as i32) << 16) | i32::from(value),
        None => 0,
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
        | (u32::from(FAILED.load(Ordering::Acquire)) << 3)
        | (u32::from(HISTORY_FAILED.load(Ordering::Acquire)) << 2)
}
mod protocol;

use std::os::windows::process::CommandExt;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::OnceLock;
use std::thread;
use std::time::{Duration, Instant};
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
    FORCE.store(true, Ordering::Release);
    if let Some(t) = START.get() {
        t.unpark();
        return;
    }
    if let Ok(handle) = thread::Builder::new().name("battery".into()).spawn(|| {
        let mut scanner = discovery::Scanner::default();
        let mut last_record = 0u64;
        let mut previous = Vec::new();
        loop {
            if PAUSED.load(Ordering::Acquire) {
                thread::park_timeout(Duration::from_secs(60));
                continue;
            }
            BUSY.store(true, Ordering::Release);
            let generation = CHANGE.load(Ordering::Acquire);
            let force = FORCE.swap(false, Ordering::AcqRel);
            let guard = MOUSE_IO.lock().unwrap_or_else(|e| e.into_inner());
            let (rows, failed) = scanner.scan(force);
            if generation != CHANGE.load(Ordering::Acquire) || PAUSED.load(Ordering::Acquire) {
                BUSY.store(false, Ordering::Release);
                continue;
            }
            let time = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap_or_default()
                .as_millis() as u64;
            let values = rows.iter().map(|r| (r.id, r.code)).collect::<Vec<_>>();
            if let Some(dir) = HISTORY
                .get()
                .filter(|_| KEEP_HISTORY.load(Ordering::Acquire))
            {
                if previous != values || time.abs_diff(last_record) >= 30000 {
                    let failed = history::append(dir, time / 1000, &values).is_err();
                    HISTORY_FAILED.store(failed, Ordering::Release);
                    if !failed {
                        last_record = time;
                        previous = values;
                    }
                }
            }
            publish(rows, failed, time);
            drop(guard);
            BUSY.store(false, Ordering::Release);
            thread::park_timeout(Duration::from_secs(u64::from(
                INTERVAL.load(Ordering::Acquire),
            )));
        }
    }) {
        let _ = START.set(handle.thread().clone());
    }
}
