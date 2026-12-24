//! G502 X LIGHTSPEED sensor 0. Writes are limited to a volatile resolution
//! or an existing DPI index. No profile, flash or mode modifications.
use super::{mouse_dpi, single, Device, HID};
use std::{thread, time::Duration};

pub(super) const OK: u32 = 0;
const STALE: u32 = 2;
const UNSUPPORTED: u32 = 3;
const UNCONFIRMED: u32 = 4;

fn supported(bytes: &[u8], dpi: u16) -> bool {
    if bytes.first() != Some(&0) || !(50..=25600).contains(&dpi) {
        return false;
    }
    let mut words = bytes[1..]
        .chunks_exact(2)
        .map(|b| u16::from_be_bytes([b[0], b[1]]));
    let mut previous = 0;
    let mut matched = false;
    while let Some(word) = words.next() {
        if word == 0 {
            return matched;
        }
        if word & 0xe000 == 0xe000 {
            let Some(end) = words.next() else {
                return false;
            };
            let step = word & 0x1fff;
            if previous == 0 || step == 0 || end <= previous || end > 25600 {
                return false;
            }
            if dpi > previous && dpi <= end && (dpi - previous) % step == 0 {
                matched = true;
            }
            previous = end;
        } else {
            if word <= previous || !(50..=25600).contains(&word) {
                return false;
            }
            matched |= dpi == word;
            previous = word;
        }
    }
    false
}
fn checksum(bytes: &[u8]) -> u16 {
    let mut crc = 0xffffu16;
    for b in bytes {
        crc ^= u16::from(*b) << 8;
        for _ in 0..8 {
            crc = if crc & 0x8000 == 0 {
                crc << 1
            } else {
                (crc << 1) ^ 0x1021
            };
        }
    }
    crc
}
fn slots(sector: &[u8], format: u8) -> Option<[u16; 5]> {
    let (start, stride) = match format {
        2..=4 => (3, 2),
        7 | 8 => (4, 5),
        _ => return None,
    };
    let n = sector.len();
    if !(64..=1024).contains(&n)
        || checksum(&sector[..n - 2]) != u16::from_be_bytes([sector[n - 2], sector[n - 1]])
    {
        return None;
    }
    let mut values = [0u16; 5];
    for (i, v) in values.iter_mut().enumerate() {
        let pos = start + stride * i;
        let x = u16::from_le_bytes([sector[pos], sector[pos + 1]]);
        if matches!(x, 0 | 65535) {
            continue;
        }
        if !(50..=25600).contains(&x)
            || (stride == 5 && x != u16::from_le_bytes([sector[pos + 2], sector[pos + 3]]))
        {
            return None;
        }
        *v = x;
    }
    Some(values)
}

impl DpiTransport for Device {
    fn dpi_request(&self, index: u8, fn_id: u8, params: &[u8]) -> Option<[u8; 16]> {
        let mut req = [0u8; 20];
        req[..4].copy_from_slice(&[0x11, 1, index, (fn_id << 4) | 9]);
        req.get_mut(4..4 + params.len())?.copy_from_slice(params);
        let mut result = None;
        for swid in [0x0a, 0x0e] {
            req[3] = (fn_id << 4) | swid;
            result = self.query_timed::<20>(
                &req,
                |r| r[..4] == req[..4] || (r[1] == 1 && r[2] == 0xff && r[3..5] == req[2..4]),
                200,
            );
            if result.is_some() || matches!(fn_id, 3 | 12) {
                break;
            }
        }
        #[cfg(test)]
        if result.is_none() || result.is_some_and(|r| r[2] == 0xff) {
            eprintln!(
                "No response for feature {index} function {fn_id}, error={:?}",
                result.map(|r| r[5])
            );
        }
        let reply = result?;
        if reply[2] == 0xff {
            return None;
        }
        reply[4..].try_into().ok()
    }
}

trait DpiTransport {
    fn dpi_request(&self, index: u8, fn_id: u8, params: &[u8]) -> Option<[u8; 16]>;
    fn dpi_feature(&self, id: u16) -> Option<u8> {
        let idx = self.dpi_request(0, 0, &id.to_be_bytes())?[0];
        (1..=254).contains(&idx).then_some(idx)
    }
    fn dpi_identity(&self) -> Option<[u8; 4]> {
        let f = self.dpi_feature(5)?;
        let len = usize::from(self.dpi_request(f, 0, &[])?[0]);
        if !(6..=64).contains(&len) {
            return None;
        }
        let mut data = Vec::new();
        while data.len() < len {
            data.extend_from_slice(&self.dpi_request(f, 1, &[data.len() as u8])?);
        }
        let name = std::str::from_utf8(&data[..len])
            .ok()?
            .trim_matches(char::from(0))
            .trim()
            .to_uppercase();
        let kind = self.dpi_request(f, 2, &[])?[0];
        #[cfg(test)]
        eprintln!("Device: {name} kind={kind}");
        if !name.contains("G502 X") || !(3..=5).contains(&kind) {
            return None;
        }
        let unit: [u8; 4] = self.dpi_request(self.dpi_feature(3)?, 0, &[])?[1..5]
            .try_into()
            .ok()?;
        (unit != [0; 4] && unit != [255; 4]).then_some(unit)
    }
    fn dpi_stage(&self, expected: u16, wanted: u16) -> Option<(u8, u8)> {
        let f = self.dpi_feature(0x8100)?;
        if self.dpi_request(f, 2, &[])?[0] != 1 {
            return None;
        }
        let active = self.dpi_request(f, 4, &[])?;
        let sector = u16::from_be_bytes([active[0], active[1]]);
        if sector == 0 || sector == 0xffff {
            return None;
        }
        let info = self.dpi_request(f, 0, &[])?;
        let len = u16::from_be_bytes([info[7], info[8]]) as usize;
        if !(64..=1024).contains(&len) {
            return None;
        }
        let mut block = vec![0u8; len];
        for pos in (0..len).step_by(16) {
            let off = pos.min(len - 16);
            let [hi, lo] = (off as u16).to_be_bytes();
            block[off..off + 16].copy_from_slice(&self.dpi_request(
                f,
                5,
                &[active[0], active[1], hi, lo],
            )?);
        }
        let values = slots(&block, info[1])?;
        let selected = self.dpi_request(f, 11, &[])?[0] as usize;
        if values.get(selected) != Some(&expected)
            || self.dpi_request(f, 4, &[])?[..2] != active[..2]
        {
            return None;
        }
        #[cfg(test)]
        eprintln!("Verified volatile slots: {values:?}");
        Some((f, values.iter().position(|v| *v == wanted)? as u8))
    }
}
fn plan(current: u16, expected: u16, target: u16, list: &[u8]) -> Result<bool, u32> {
    if target == 0 || current == target {
        return Ok(false);
    }
    if current != expected {
        return Err(STALE);
    }
    if !supported(list, target) || !supported(list, current) {
        return Err(UNSUPPORTED);
    }
    Ok(true)
}
pub(super) fn control(target: u16, expected: u16) -> Option<(u32, u16)> {
    // Retry only a missing read, inside the existing two-second worker limit.
    // Never repeat a write whose result may have been lost.
    let start = std::time::Instant::now();
    let first = control_once(target, expected);
    if target == 0 && first.is_none() && start.elapsed() < Duration::from_millis(900) {
        thread::sleep(Duration::from_millis(85));
        return control_once(0, expected);
    }
    first
}

fn control_once(target: u16, expected: u16) -> Option<(u32, u16)> {
    let dev = single(&HID, r"\\?\hid#vid_046d&pid_c547&mi_02&col02#", "")?;
    if !dev.checked(0x046d, 0xc547, 0xff00, 2, 20, 0x11) || !super::g502(&dev) {
        return None;
    }
    transfer(&dev, target, expected)
}

fn transfer(dev: &impl DpiTransport, target: u16, expected: u16) -> Option<(u32, u16)> {
    let feature = dev.dpi_feature(0x2201)?;
    let read = || mouse_dpi(&dev.dpi_request(feature, 2, &[0])?);
    // A read-only sync uses the same two requests as the periodic poll.
    // Sleeping mice may answer GetSensorDpi but skip the capability list.
    if target == 0 {
        return Some((OK, read()?));
    }
    if dev.dpi_request(feature, 0, &[])?[0] == 0 {
        return None;
    }
    let list = dev.dpi_request(feature, 1, &[0])?;
    let current = read()?;
    match plan(current, expected, target, &list) {
        Ok(false) => return Some((OK, current)),
        Err(reason) => return Some((reason, current)),
        Ok(true) => {}
    }
    let identity = dev.dpi_identity()?;
    let stage = dev.dpi_stage(current, target);
    if dev.dpi_identity()? != identity || dev.dpi_feature(0x2201)? != feature {
        return None;
    }
    let fresh = read()?;
    if fresh != expected {
        return Some((STALE, fresh));
    }
    if let Some((profile, index)) = stage {
        if dev.dpi_feature(0x8100)? != profile || dev.dpi_request(profile, 2, &[])?[0] != 1 {
            return Some((STALE, fresh));
        }
        let _ = dev.dpi_request(profile, 12, &[index]);
    } else {
        let [hi, lo] = target.to_be_bytes();
        let _ = dev.dpi_request(feature, 3, &[0, hi, lo]);
    }
    thread::sleep(Duration::from_millis(60));
    let mut confirmed = read();
    if confirmed != Some(target) {
        thread::sleep(Duration::from_millis(100));
        confirmed = read();
    }
    if dev.dpi_identity() != Some(identity) {
        return Some((UNCONFIRMED, 0));
    }
    Some((
        if confirmed == Some(target) {
            OK
        } else {
            UNCONFIRMED
        },
        confirmed.unwrap_or(0),
    ))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::{Cell, RefCell};

    // Model sensor 0, units and existing profile slots without opening a HID handle.
    struct Fixture {
        current: Cell<u16>,
        writes: RefCell<Vec<(u8, u8, Vec<u8>)>>,
        ignored: bool,
        replaced: bool,
        checks: Cell<u8>,
    }
    impl Fixture {
        fn new() -> Self {
            Self {
                current: Cell::new(1600),
                writes: RefCell::new(vec![]),
                ignored: false,
                replaced: false,
                checks: Cell::new(0),
            }
        }
    }
    impl DpiTransport for Fixture {
        fn dpi_feature(&self, id: u16) -> Option<u8> {
            match id {
                0x2201 => Some(6),
                0x8100 => Some(9),
                _ => None,
            }
        }
        fn dpi_identity(&self) -> Option<[u8; 4]> {
            let n = self.checks.get();
            self.checks.set(n + 1);
            Some([1, 2, 3, if self.replaced { n } else { 0 }])
        }
        fn dpi_stage(&self, _: u16, target: u16) -> Option<(u8, u8)> {
            (target == 800).then_some((9, 0))
        }
        fn dpi_request(&self, f: u8, k: u8, p: &[u8]) -> Option<[u8; 16]> {
            let mut out = [0; 16];
            match (f, k, p) {
                (6, 0, []) | (9, 2, []) => out[0] = 1,
                (6, 1, [0]) => out[..7].copy_from_slice(&[0, 0, 100, 224, 50, 100, 0]),
                (6, 2, [0]) => out[1..3].copy_from_slice(&self.current.get().to_be_bytes()),
                (6, 3, [0, _, _]) | (9, 12, [0]) => {
                    self.writes.borrow_mut().push((f, k, p.to_vec()));
                    if !self.ignored {
                        self.current.set(if k == 12 {
                            800
                        } else {
                            u16::from_be_bytes([p[1], p[2]])
                        });
                    }
                }
                _ => panic!("unexpected operation {f} {k}"),
            }
            Some(out)
        }
    }
    #[test]
    fn sync_is_read_only_and_does_not_need_capability_queries() {
        struct Sensor;
        impl DpiTransport for Sensor {
            fn dpi_request(&self, index: u8, function: u8, params: &[u8]) -> Option<[u8; 16]> {
                let mut r = [0; 16];
                match (index, function, params) {
                    (0, 0, [0x22, 1]) => r[0] = 7,
                    (7, 2, [0]) => r[1..3].copy_from_slice(&800u16.to_be_bytes()),
                    _ => panic!("unexpected transaction during sync"),
                }
                Some(r)
            }
        }
        assert_eq!(transfer(&Sensor, 0, 1600), Some((OK, 800)));
    }
    #[test]
    fn confirms_both_volatile_switch_paths() {
        let mouse = Fixture::new();
        assert_eq!(transfer(&mouse, 0, 0), Some((OK, 1600)));
        assert!(mouse.writes.borrow().is_empty());
        assert_eq!(transfer(&mouse, 800, 1600), Some((OK, 800)));
        assert_eq!(transfer(&mouse, 400, 800), Some((OK, 400)));
        assert_eq!(
            *mouse.writes.borrow(),
            vec![(9, 12, vec![0]), (6, 3, vec![0, 1, 144])]
        );
    }
    #[test]
    fn never_claim_success_on_unconfirmed_writes() {
        let mut mouse = Fixture::new();
        mouse.replaced = true;
        assert_eq!(transfer(&mouse, 800, 1600), None);
        assert!(mouse.writes.borrow().is_empty());
        mouse.replaced = false;
        mouse.ignored = true;
        assert_eq!(transfer(&mouse, 400, 1600), Some((UNCONFIRMED, 1600)));
        assert_eq!(mouse.writes.borrow().len(), 1);
    }
    #[test]
    fn guard_and_capabilities() {
        let list = [0, 0, 100, 0xe0, 50, 100, 0, 0, 0];
        assert_eq!(plan(1600, 0, 0, &list), Ok(false));
        assert_eq!(plan(1600, 1600, 1600, &list), Ok(false));
        assert_eq!(plan(1600, 800, 400, &list), Err(STALE));
        assert_eq!(plan(1600, 1600, 401, &list), Err(UNSUPPORTED));
        assert_eq!(plan(1600, 1600, 3200, &list), Ok(true));
        assert!(!supported(&list[..7], 400));
        assert!(!supported(&[0, 0, 100, 0xe0, 0, 100, 0, 0, 0], 100));
        assert!(supported(&[0, 1, 144, 3, 32, 0, 0], 800));
        assert!(!supported(&[0, 1, 144, 3, 32, 0, 0], 600));
    }
    #[test]
    fn profile_crc_and_layout() {
        let mut sector = [0u8; 255];
        sector[3..5].copy_from_slice(&800u16.to_le_bytes());
        let crc = checksum(&sector[..253]);
        sector[253..].copy_from_slice(&crc.to_be_bytes());
        assert_eq!(slots(&sector, 2), Some([800, 0, 0, 0, 0]));
        assert_eq!(slots(&sector, 5), None);
        sector[6] = 1;
        assert_eq!(slots(&sector, 2), None);
        assert_eq!(checksum(b"123456789"), 0x29b1);
    }
    #[test]
    #[ignore = "requires a connected G502 X LIGHTSPEED"]
    fn read_g502_no_change() {
        let dev = single(&HID, r"\\?\hid#vid_046d&pid_c547&mi_02&col02#", "").unwrap();
        assert!(dev.checked(0x046d, 0xc547, 0xff00, 2, 20, 0x11));
        let (status, current) = transfer(&dev, 0, 0).unwrap();
        assert_eq!(status, OK);
        assert!(dev.dpi_identity().is_some());
        let _ = dev.dpi_stage(current, current);
        let f = dev.dpi_feature(0x2201).unwrap();
        let list = dev.dpi_request(f, 1, &[0]).unwrap();
        eprintln!("Current {current}, bounds={:02x?}", &list[..9]);
        for v in [400, 800, 1600, 3200] {
            assert!(supported(&list, v));
        }
    }
}
