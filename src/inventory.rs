//! HID enumeration in the short-lived inventory worker. No input reports from
//! keyboard / mouse collections are ever read. Only a proven vendor interface
//! can receive the read-only Galaxy or gamepad queries.
use super::*;
use serde_json::{json, Value};
use std::collections::BTreeMap;

#[repr(C)]
struct PropertyKey(Guid, u32);
#[link(name = "cfgmgr32")]
extern "system" {
    fn CM_Get_Device_Interface_PropertyW(
        path: *const u16,
        key: *const PropertyKey,
        typ: *mut u32,
        data: *mut u8,
        size: *mut u32,
        flags: u32,
    ) -> u32;
    fn CM_Locate_DevNodeW(node: *mut u32, id: *mut u16, flags: u32) -> u32;
    fn CM_Get_DevNode_PropertyW(
        node: u32,
        key: *const PropertyKey,
        typ: *mut u32,
        data: *mut u8,
        size: *mut u32,
        flags: u32,
    ) -> u32;
}
fn container(path: &[u16]) -> Option<[u8; 16]> {
    let instance = PropertyKey(
        Guid(
            0x78c34fc8,
            0x104a,
            0x4aca,
            [0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57],
        ),
        256,
    );
    let key = PropertyKey(
        Guid(
            0x8c7ed206,
            0x3f8a,
            0x4827,
            [0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c],
        ),
        2,
    );
    let mut id = [0u16; 512];
    let (mut size, mut typ, mut node) = (1024, 0, 0);
    let mut out = [0u8; 16];
    unsafe {
        if CM_Get_Device_Interface_PropertyW(
            path.as_ptr(),
            &instance,
            &mut typ,
            id.as_mut_ptr().cast(),
            &mut size,
            0,
        ) != 0
            || typ != 18
            || !id.contains(&0)
            || CM_Locate_DevNodeW(&mut node, id.as_mut_ptr(), 0) != 0
        {
            return None;
        }
        size = 16;
        if CM_Get_DevNode_PropertyW(node, &key, &mut typ, out.as_mut_ptr(), &mut size, 0) != 0
            || typ != 13
            || size != 16
            || out == [0; 16]
        {
            return None;
        }
    }
    Some(out)
}
fn open(path: &[u16], access: u32) -> Option<Device> {
    let h = unsafe { CreateFileW(path.as_ptr(), access, 3, 0, 3, 0x40000000, 0) };
    (h != -1).then(|| Device(h))
}
#[derive(Default)]
struct Group {
    name: String,
    mouse: bool,
    keyboard: bool,
    gamepad: bool,
    xinput: bool,
    maker: String,
    pad_paths: Vec<Vec<u16>>,
    bt: bool,
    status: Vec<Vec<u16>>,
    sibling: bool,
    physical: bool,
}
fn galaxy(name: &str) -> bool {
    let cleaned: String = name
        .chars()
        .filter(|c| c.is_ascii_alphanumeric())
        .map(|c| c.to_ascii_lowercase())
        .collect();
    let short = cleaned
        .strip_prefix("vter")
        .or_else(|| cleaned.strip_prefix("feker"))
        .unwrap_or(&cleaned);
    ["galaxy80", "galaxy100"].iter().any(|model| {
        short.strip_prefix(model).is_some_and(|suffix| {
            matches!(
                suffix,
                "" | "pro"
                    | "24g"
                    | "dongle"
                    | "keyboard"
                    | "wirelesskeyboard"
                    | "pro24g"
                    | "prodongle"
            )
        })
    })
}
fn info_level(frame: &[u8]) -> Option<u8> {
    if frame.len() != 33
        || !frame.starts_with(&[0, 0x55, 0x10, 0x18, 0])
        || !(1..=100).contains(&frame[26])
    {
        return None;
    }
    Some(frame[26])
}
fn status(frame: &[u8]) -> Option<u8> {
    if frame.len() != 33
        || !frame.starts_with(&[0, 0x20, 1, 0])
        || !(1..=100).contains(&frame[4])
        || frame[1..32].iter().copied().fold(0u8, u8::wrapping_add) != frame[32]
    {
        return None;
    }
    Some(frame[4])
}
impl Group {
    fn pad_info(&self) -> Option<Value> {
        // Stay on one physical unit for all three replies, even with multiple
        // matching controllers. Recheck the live handle after opening for I/O.
        if self.bt || self.pad_paths.len() != 1 {
            return None;
        }
        let dev = open(&self.pad_paths[0], 0xc0000000)?;
        if !dev.checked(PAD_USB.0, PAD_USB.1, 0xff7a, 1, 65, 0) {
            return None;
        }
        let power = pad_power(&dev);
        let model = dev.query_timed::<65>(&PAD_MODEL, |f| pad_model(f).is_some(), 150);
        let marker = model.as_ref().and_then(|f| pad_model(f));
        if power.is_none() && marker.is_none() {
            return None;
        }
        let cable = dev
            .query_timed::<65>(&PAD_LINK, |f| pad_cable(f).is_some(), 150)
            .and_then(|f| pad_cable(&f));
        Some(
            json!({"model":marker, "cable":cable, "percent":power.map(|r|r.percent),
            "charging":power.and_then(|r|r.charging)}),
        )
    }
    fn galaxy_battery(&self, vid: u16, pid: u16) -> Option<u8> {
        if (vid, pid) != (0x05ac, 0x024f)
            || !self.physical
            || !self.keyboard
            || self.bt
            || !self.sibling
            || self.status.len() != 1
            || !galaxy(&self.name)
        {
            return None;
        }
        let dev = open(&self.status[0], 0xc0000000)?;
        if !dev.checked(vid, pid, 0xff60, 0x61, 33, 0) || !galaxy(&dev.product()) {
            return None;
        }
        let mut req = [0u8; 33];
        req[1] = 0x20;
        req[2] = 1;
        req[32] = 0x21;
        if let Some(reply) = dev.query_timed::<33>(&req, |f| status(f).is_some(), 220) {
            return status(&reply);
        }
        // Second read-only Sonix status layout. Both probes are restricted to
        // a named keyboard with a proven dual-collection 33/65 descriptor.
        let info = [0, 0xaa, 0x10, 0x18, 0];
        info_level(&dev.query_timed::<33>(&info, |f| info_level(f).is_some(), 220)?)
    }
}
pub(crate) fn inventory(read_battery: bool) -> Value {
    let mut groups = BTreeMap::<(u16, u16, u64), Group>::new();
    let mut list = paths(&HID);
    list.sort();
    let topology = crate::discovery::hash(&list);
    for path in list.iter().take(512) {
        let wide: Vec<_> = path.encode_utf16().chain([0]).collect();
        let Some(dev) = open(&wide, 0) else { continue };
        let bt = path.contains("bth") || path.contains("{00001812") || path.contains("{00001124");
        let mut a = Attr {
            size: std::mem::size_of::<Attr>() as u32,
            vid: 0,
            pid: 0,
            version: 0,
        };
        let mut prep = null_mut();
        let mut caps = [0u16; 32];
        unsafe {
            if HidD_GetAttributes(dev.0, &mut a) == 0
                || HidD_GetPreparsedData(dev.0, &mut prep) == 0
            {
                continue;
            }
            let rc = HidP_GetCaps(prep, caps.as_mut_ptr());
            HidD_FreePreparsedData(prep);
            if rc != 0x110000 {
                continue;
            }
        }
        let is_pad = caps[1] == 1 && matches!(caps[0], 4 | 5);
        // Bluetooth HID controllers can omit the USB vendor ID. They are
        // display-only here, and never eligible for the USB status query.
        if a.vid == 0 && !(bt && is_pad) {
            continue;
        }
        let physical = container(&wide);
        let key = physical
            .map(|c| crate::discovery::hash(&c))
            .unwrap_or_else(|| crate::discovery::hash(&(a.vid, a.pid)));
        let g = groups.entry((a.vid, a.pid, key)).or_default();
        g.physical = physical.is_some();
        g.bt |= bt;
        g.keyboard |= caps[..2] == [6, 1];
        g.mouse |= caps[..2] == [2, 1];
        g.gamepad |= is_pad;
        g.xinput |= is_pad && path.contains("&ig_");
        let is_status = (a.vid, a.pid) == PAD_USB
            && path.starts_with(r"\\?\hid#vid_413d&pid_2104&mi_02#")
            && caps[..4] == [1, 0xff7a, 65, 65];
        if is_status || is_pad {
            let product = dev.product();
            if !product.trim().is_empty() && (is_status || g.pad_paths.is_empty()) {
                g.name = product.trim().to_owned();
            }
            if g.maker.is_empty() {
                g.maker = dev.manufacturer();
            }
        }
        if is_status {
            g.pad_paths.push(wide.clone());
        }
        if g.name.is_empty() || caps[1] >= 0xff00 {
            let name = dev.product();
            if g.name.is_empty() || galaxy(&name) {
                g.name = name.trim().to_owned()
            }
        }
        if (a.vid, a.pid) == (0x05ac, 0x024f) && caps[..2] == [0x61, 0xff60] {
            if path.contains("&mi_03") && caps[2..4] == [33, 33] {
                g.status.push(wide)
            } else if path.contains("&mi_04")
                && caps[2..4] == [65, 65]
                && dev.checked(a.vid, a.pid, 0xff60, 0x61, 65, 0)
            {
                g.sibling = true
            }
        }
    }
    let mut items = Vec::new();
    let mut pad_budget = 3;
    for ((vid, pid, id), g) in groups {
        if (vid, pid) == PAD_IDLE {
            continue;
        }
        let pad = if read_battery && !g.pad_paths.is_empty() && pad_budget > 0 {
            pad_budget -= 1;
            g.pad_info()
        } else {
            None
        };
        let label = g.name.to_ascii_lowercase();
        let mouse_name = label.contains("mouse") || label.contains("鼠标") || label == "eweadn 8k";
        let keyboard_name = label.contains("keyboard") || label.contains("键盘") || galaxy(&g.name);
        let k = if (vid, pid) == PAD_USB && !g.pad_paths.is_empty() {
            3
        } else if keyboard_name && g.keyboard {
            1
        } else if g.gamepad {
            3
        } else if g.mouse && (!g.keyboard || mouse_name) {
            0
        } else if g.keyboard && !g.mouse {
            1
        } else {
            4
        };
        items.push(
            json!({"vid":vid,"pid":pid,"id":id,"kind":k,"name":g.name,"bt":g.bt,
            "pad":pad,"maker":g.maker,"xinput":g.xinput,
            "galaxy":galaxy(&g.name)&&g.keyboard,"percent":if read_battery {g.galaxy_battery(vid,pid)} else {None}}),
        );
    }
    json!({"topology":topology,"items":items})
}
#[test]
fn galaxy_is_not_an_apple_or_unidentified_dongle() {
    for product in [
        "VTER Galaxy 80",
        "Galaxy100",
        "VTER GALAXY80 Pro",
        "FEKER Galaxy80",
    ] {
        assert!(galaxy(product))
    }
    for product in ["2.4G Dongle", "Apple Keyboard", "Galaxy Buds", "Galaxy800"] {
        assert!(!galaxy(product))
    }
    let mut report = [0u8; 33];
    report[..5].copy_from_slice(&[0, 32, 1, 0, 72]);
    report[32] = 105;
    assert_eq!(status(&report), Some(72));
    report[32] = 0;
    assert_eq!(status(&report), None);
    report[4] = 0;
    report[32] = 33;
    assert_eq!(status(&report), None);
    assert_eq!(status(&report[..32]), None);
    let mut info = [0u8; 33];
    info[..5].copy_from_slice(&[0, 0x55, 0x10, 0x18, 0]);
    assert_eq!(info_level(&info), None);
    info[26] = 87;
    assert_eq!(info_level(&info), Some(87));
    info[4] = 1;
    assert_eq!(info_level(&info), None);
    let g = Group {
        name: "VTER Galaxy80".into(),
        keyboard: true,
        ..Default::default()
    };
    assert!(g.galaxy_battery(0x05ac, 0x024f).is_none());
}
