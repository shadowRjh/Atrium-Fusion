//! Windows x64 only. Hardware I/O runs in a bounded, short-lived child process.
use crate::protocol::*;
#[path = "dpi.rs"]
mod dpi;
pub(crate) fn mouse_control(target: u16, expected: u16) -> Option<(u32, u16)> {
    dpi::control(target, expected)
}
use std::ptr::{null, null_mut};
type Handle = isize;
#[repr(C)]
struct Guid(u32, u16, u16, [u8; 8]);
const HID: Guid = Guid(
    0x4d1e55b2,
    0xf16f,
    0x11cf,
    [0x88, 0xcb, 0, 0x11, 0x11, 0, 0, 0x30],
);
const AUDIO: Guid = Guid(
    0x6994ad04,
    0x93ef,
    0x11d0,
    [0xa3, 0xcc, 0, 0xa0, 0xc9, 0x22, 0x31, 0x96],
);
const MISIOM: Guid = Guid(
    0x50894fa4,
    0x9206,
    0x4a91,
    [0x87, 0x28, 0xcf, 0x6f, 0x26, 0x8f, 0x27, 0x1d],
);
#[repr(C)]
struct Attr {
    size: u32,
    vid: u16,
    pid: u16,
    version: u16,
}
#[link(name = "cfgmgr32")]
extern "system" {
    fn CM_Get_Device_Interface_List_SizeW(
        n: *mut u32,
        class: *const Guid,
        id: *const u16,
        flags: u32,
    ) -> u32;
    fn CM_Get_Device_Interface_ListW(
        class: *const Guid,
        id: *const u16,
        p: *mut u16,
        n: u32,
        flags: u32,
    ) -> u32;
}
#[link(name = "hid")]
extern "system" {
    fn HidD_GetAttributes(h: Handle, a: *mut Attr) -> u8;
    fn HidD_GetProductString(h: Handle, p: *mut u16, n: u32) -> u8;
    fn HidD_GetManufacturerString(h: Handle, p: *mut u16, n: u32) -> u8;
    fn HidD_GetPreparsedData(h: Handle, p: *mut *mut u8) -> u8;
    fn HidD_FreePreparsedData(p: *mut u8) -> u8;
    fn HidP_GetCaps(p: *mut u8, c: *mut u16) -> i32;
    fn HidP_GetValueCaps(t: i32, c: *mut u8, n: *mut u16, p: *mut u8) -> i32;
    fn HidP_GetButtonCaps(t: i32, c: *mut u8, n: *mut u16, p: *mut u8) -> i32;
}
#[link(name = "kernel32")]
extern "system" {
    fn CreateFileW(
        name: *const u16,
        access: u32,
        share: u32,
        sa: usize,
        mode: u32,
        flags: u32,
        template: usize,
    ) -> Handle;
    fn CreateEventW(sa: usize, manual: i32, initial: i32, name: *const u16) -> Handle;
    fn GetLastError() -> u32;
    fn GetOverlappedResult(h: Handle, ov: usize, n: *mut u32, wait: i32) -> i32;
    fn GetOverlappedResultEx(h: Handle, ov: usize, n: *mut u32, ms: u32, alertable: i32) -> i32;
    fn CancelIoEx(h: Handle, ov: usize) -> i32;
    fn CloseHandle(h: Handle) -> i32;
    fn ReadFile(h: Handle, p: *mut u8, n: u32, done: *mut u32, ov: usize) -> i32;
    fn WriteFile(h: Handle, p: *const u8, n: u32, done: *mut u32, ov: usize) -> i32;
    fn DeviceIoControl(
        h: Handle,
        op: u32,
        buf: *mut u32,
        size: u32,
        out: *mut u8,
        count: u32,
        done: *mut u32,
        ov: usize,
    ) -> i32;
}
fn paths(g: &Guid) -> Vec<String> {
    let mut size = 0;
    unsafe {
        if CM_Get_Device_Interface_List_SizeW(&mut size, g, null(), 0) != 0
            || !(2..=1_048_576).contains(&size)
        {
            return vec![];
        }
        let mut buf = vec![0u16; size as usize];
        if CM_Get_Device_Interface_ListW(g, null(), buf.as_mut_ptr(), size, 0) != 0 {
            return vec![];
        }
        buf.split(|v| *v == 0)
            .filter(|v| !v.is_empty())
            .filter_map(|v| String::from_utf16(v).ok())
            .map(|v| v.to_ascii_lowercase())
            .collect()
    }
}
struct Device(Handle);
impl Drop for Device {
    fn drop(&mut self) {
        unsafe {
            CloseHandle(self.0);
        }
    }
}
fn single(g: &Guid, prefix: &str, suffix: &str) -> Option<Device> {
    let mut matches = paths(g)
        .into_iter()
        .filter(|s| s.starts_with(prefix) && s.ends_with(suffix));
    let path = matches.next()?;
    if matches.next().is_some() {
        return None;
    }
    let p: Vec<_> = path.encode_utf16().chain([0]).collect();
    let h = unsafe {
        CreateFileW(
            p.as_ptr(),
            0xc0000000,
            3,
            0,
            3,
            if prefix.contains("hid#") {
                0x40000000
            } else {
                0
            },
            0,
        )
    };
    (h != -1).then(|| Device(h))
}

impl Device {
    fn checked(&self, vid: u16, pid: u16, page: u16, usage: u16, len: u16, report: u8) -> bool {
        let mut a = Attr {
            size: std::mem::size_of::<Attr>() as u32,
            vid: 0,
            pid: 0,
            version: 0,
        };
        let mut prep = null_mut();
        unsafe {
            if HidD_GetAttributes(self.0, &mut a) == 0
                || (a.vid, a.pid) != (vid, pid)
                || HidD_GetPreparsedData(self.0, &mut prep) == 0
            {
                return false;
            }
            let mut caps = [0u16; 32];
            let mut valid = HidP_GetCaps(prep, caps.as_mut_ptr()) == 0x110000
                && caps[..4] == [usage, page, len, len];
            if cfg!(debug_assertions) {
                eprintln!("caps={caps:?}, valid={valid}");
            }
            // HIDP_CAPS fields 23..28 list input/output buttons, values and data indices.
            for (kind, base) in [(0, 23), (1, 26)] {
                if !valid || (caps[base] == 0 && caps[base + 1] == 0) {
                    valid = false;
                    break;
                }
                for i in 0..2 {
                    let mut n = caps[base + i];
                    if n == 0 {
                        continue;
                    }
                    if n > 64 {
                        valid = false;
                        break;
                    }
                    // Both HIDP_VALUE_CAPS and HIDP_BUTTON_CAPS are 72 bytes on Windows x64.
                    let mut buf = [0u32; 18 * 64];
                    let p = buf.as_mut_ptr().cast::<u8>();
                    let rc = if i == 0 {
                        HidP_GetButtonCaps(kind, p, &mut n, prep)
                    } else {
                        HidP_GetValueCaps(kind, p, &mut n, prep)
                    };
                    if cfg!(debug_assertions) {
                        eprintln!("kind={kind}, i={i} rc={rc:x} n={n}, id={}", *p.add(2));
                    }
                    if rc != 0x110000
                        || n != caps[base + i]
                        || (0..n as usize).any(|j| *p.add(j * 72 + 2) != report)
                    {
                        valid = false;
                        break;
                    }
                }
            }
            HidD_FreePreparsedData(prep);
            valid
        }
    }
    fn product(&self) -> String {
        let mut p = [0u16; 126];
        if unsafe { HidD_GetProductString(self.0, p.as_mut_ptr(), 252) } == 0 {
            return String::new();
        }
        String::from_utf16_lossy(p.split(|c| *c == 0).next().unwrap_or_default())
    }
    fn manufacturer(&self) -> String {
        let mut p = [0u16; 126];
        if unsafe { HidD_GetManufacturerString(self.0, p.as_mut_ptr(), 252) } == 0 {
            return String::new();
        }
        String::from_utf16_lossy(p.split(|c| *c == 0).next().unwrap_or_default())
    }
    fn query<const N: usize>(
        &self,
        request: &[u8],
        accept: impl Fn(&[u8]) -> bool,
    ) -> Option<[u8; N]> {
        self.query_timed(request, accept, u32::MAX)
    }
    fn query_timed<const N: usize>(
        &self,
        request: &[u8],
        accept: impl Fn(&[u8]) -> bool,
        timeout: u32,
    ) -> Option<[u8; N]> {
        let started = std::time::Instant::now();
        let mut buf = [0u8; N];
        buf.get_mut(..request.len())?.copy_from_slice(request);
        let mut done = 0;
        unsafe {
            // Queue a read first so a fast reply cannot be lost. Blocking waits are
            // isolated in the helper and bounded by the parent process.
            let read_event = Device(CreateEventW(0, 1, 0, null()));
            let write_event = Device(CreateEventW(0, 1, 0, null()));
            if read_event.0 == 0 || write_event.0 == 0 {
                return None;
            }
            for i in 0..8 {
                let mut input = [0u8; N];
                let mut read = [0usize, 0, 0, read_event.0 as usize];
                let rp = read.as_mut_ptr() as usize;
                if ReadFile(self.0, input.as_mut_ptr(), N as u32, &mut done, rp) == 0
                    && GetLastError() != 997
                {
                    return None;
                }
                if i == 0 {
                    let mut write = [0usize, 0, 0, write_event.0 as usize];
                    let wp = write.as_mut_ptr() as usize;
                    if (WriteFile(self.0, buf.as_ptr(), N as u32, &mut done, wp) == 0
                        && GetLastError() != 997)
                        || GetOverlappedResult(self.0, wp, &mut done, 1) == 0
                        || done != N as u32
                    {
                        CancelIoEx(self.0, rp);
                        GetOverlappedResult(self.0, rp, &mut done, 1);
                        return None;
                    }
                }
                let remaining = timeout.saturating_sub(started.elapsed().as_millis() as u32);
                if GetOverlappedResultEx(self.0, rp, &mut done, remaining, 0) == 0 {
                    CancelIoEx(self.0, rp);
                    GetOverlappedResult(self.0, rp, &mut done, 1);
                    return None;
                }
                if done != N as u32 {
                    return None;
                }
                if cfg!(debug_assertions) {
                    eprintln!("reply header {:02x?}", &input[..6]);
                }
                if accept(&input) {
                    return Some(input);
                }
            }
        }
        None
    }
}
fn nut() -> Option<Reading> {
    let dev = single(&HID, r"\\?\hid#vid_0c45&pid_fef9&mi_03#", "")?;
    if !dev.checked(0x0c45, 0xfef9, 0xff60, 0x61, 65, 0) || dev.product().trim() != "NUT75 2.4G" {
        return None;
    }
    keyboard(&dev.query::<65>(&NUT, |r| r.starts_with(&[0, 0x55, 0x10]))?)
}
fn pad() -> Option<Reading> {
    let dev = single(&HID, r"\\?\hid#vid_413d&pid_2104&mi_02#", "")?;
    if !dev.checked(PAD_USB.0, PAD_USB.1, 0xff7a, 1, 65, 0) {
        return None;
    }
    pad_power(&dev)
}
fn pad_power(dev: &Device) -> Option<Reading> {
    gamepad(&dev.query_timed::<65>(&PAD, |r| gamepad(r).is_some(), 240)?)
}
// The C547 receiver is shared by several Logitech models. Verify the
// paired unit via HID++ feature 0x0005 before choosing this fast path.
fn g502(dev: &Device) -> bool {
    let query = |feature: u8, function: u8, offset: u8, arg: u8| {
        let frame = [0x11, 1, feature, function | 0x0a, offset, arg];
        dev.query_timed::<20>(&frame, |r| r[..4] == frame[..4], 160)
    };
    let Some(feature) = query(0, 0, 0, 5)
        .map(|r| r[4])
        .filter(|f| (1..=254).contains(f))
    else {
        return false;
    };
    let Some(len) = query(feature, 0, 0, 0)
        .map(|r| r[4])
        .filter(|n| (1..=48).contains(n))
    else {
        return false;
    };
    let mut model = Vec::new();
    for i in (0..len).step_by(16) {
        let Some(reply) = query(feature, 0x10, i, 0) else {
            return false;
        };
        model.extend_from_slice(&reply[4..]);
    }
    std::str::from_utf8(&model[..len as usize]).is_ok_and(|name| {
        name.trim_matches([' ', '\0'])
            .eq_ignore_ascii_case("G502 X LIGHTSPEED")
    })
}
fn logitech() -> Option<(Reading, u16)> {
    let dev = single(&HID, r"\\?\hid#vid_046d&pid_c547&mi_02&col02#", "")?;
    if !dev.checked(0x046d, 0xc547, 0xff00, 2, 20, 0x11) || !g502(&dev) {
        return None;
    }
    // Only G502 X's primary Lightspeed slot. Look up the feature instead of hardcoding its index.
    let call = |feat: u8, func: u8, a: u8, b: u8| {
        let req = [0x11, 1, feat, func, a, b];
        dev.query::<20>(&req, |r| r[..4] == req[..4])
    };
    for (id, fn_id, sw) in [(4, 0x1e, 0x0d), (0, 0x0e, 0x0b)] {
        let index = call(0, sw, 0x10, id)?[4];
        if !(1..=0xfe).contains(&index) {
            continue;
        }
        let battery = mouse(&call(index, fn_id, 0, 0)?[4..], id == 4)?;
        // HID++ 0x2201, function 2 reads the current resolution of sensor 0.
        // Don't substitute the profile default or lose a valid battery response.
        let dpi = (|| {
            let lookup = [0x11, 1, 0, 0x0a, 0x22, 1];
            let feature = dev.query_timed::<20>(&lookup, |r| r[..4] == lookup[..4], 120)?[4];
            if !(1..=0xfe).contains(&feature) {
                return None;
            }
            let get = [0x11, 1, feature, 0x2a, 0];
            let reply = dev.query_timed::<20>(&get, |r| r[..5] == get, 120)?;
            mouse_dpi(&reply[4..])
        })();
        return Some((battery, dpi.unwrap_or(0)));
    }
    None
}
fn misiom() -> Option<Reading> {
    let prefix = r"\\?\usb#vid_39a5&pid_3ff1&mi_00#";
    let dev =
        single(&AUDIO, prefix, r"\xmosctl").or_else(|| single(&MISIOM, prefix, r"\control"))?;
    let mut request = [0u32; 32];
    request[..7].copy_from_slice(&[0x17, 0x43, 0x17, 0x87, 0, 0, 1]);
    let mut reply = [0u8; 128];
    let mut count = 0;
    if unsafe {
        DeviceIoControl(
            dev.0,
            0x2214d3,
            request.as_mut_ptr(),
            128,
            reply.as_mut_ptr(),
            128,
            &mut count,
            0,
        )
    } == 0
    {
        return None;
    }
    headset(&reply)
}
pub fn probe(index: usize) -> Option<(Reading, u16)> {
    let reading = match index {
        0 => return logitech(),
        1 => nut(),
        2 => misiom(),
        3 => pad(),
        _ => None,
    }?;
    Some((reading, 0))
}
#[path = "inventory.rs"]
mod inventory;
pub(crate) use inventory::inventory;
