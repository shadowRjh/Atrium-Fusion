//! Gamepad labels require positive evidence. A VID/PID on its own only
//! selects the protocol, never a user's brand or a battery percentage.
use super::*;
use crate::protocol::PAD_USB;

const BH02: &str = "黑鲨 黑魔导 BH02";

fn bh02(name: &str) -> bool {
    let lower = name.to_ascii_lowercase();
    let mut tokens = lower.split(|c: char| !c.is_alphanumeric());
    let compact = lower.replace([' ', '-', '_'], "");
    tokens.any(|t| t == "bh02")
        || lower.contains("黑魔导")
        || compact.contains("darkmagician")
        || compact.contains("greenghost")
        || matches!(
            lower.trim_end_matches('_'),
            "zj-black" | "bigbig won zj-black"
        )
}

fn label(d: &Value) -> String {
    let mark = title(&d["pad"]["model"]);
    let product = title(&d["name"]);
    let descriptor = format!("{} {}", title(&d["maker"]), product).to_ascii_lowercase();
    if bh02(&mark) || (mark.is_empty() && bh02(&product)) {
        return BH02.into();
    }
    if mark.eq_ignore_ascii_case("ZJ-C1pro") {
        return "BIGBIG WON Rainbow 2 Pro".into();
    }
    if !mark.is_empty() {
        return format!("游戏手柄 {mark}");
    }
    let brand = descriptor.replace(' ', "");
    if brand.contains("bigbigwon") || brand.contains("墨将") {
        return "BIGBIG WON 手柄".into();
    }
    if !brand.contains("razer") && (brand.contains("blackshark") || brand.contains("黑鲨")) {
        return "黑鲨手柄".into();
    }
    "游戏手柄".into()
}

pub(super) fn normalize_reader(row: &mut Row, approximate: bool) {
    if row.provider == "bluetooth" && matches!(row.kind, 3 | 4) && bh02(&row.name) {
        row.kind = 3;
        row.name = BH02.into();
    }
    if row.kind != 3 {
        return;
    }
    if row.provider == "bluetooth" {
        row.transport = "蓝牙".into();
    } else if row.provider == "xinput" {
        row.transport = if approximate {
            "XInput · 档位估算"
        } else {
            "XInput"
        }
        .into();
    } else if row.pair == PAD_USB {
        if bh02(&row.name) {
            row.name = BH02.into();
        } else if row.name.eq_ignore_ascii_case("BIGBIG WON Controller") {
            row.name = "游戏手柄".into();
        }
    }
}

pub(super) fn usb(list: &[Value], doc: &Value) -> Vec<Row> {
    let devices: Vec<_> = list
        .iter()
        .filter(|v| identity(v) == PAD_USB && v["kind"] == 3 && v["bt"] != true && v["id"].is_u64())
        .collect();
    let mut out = Vec::new();
    for v in &devices {
        let pad = &v["pad"];
        let mut code = encoded(&pad["percent"]);
        if code != 0 && pad["charging"] == true {
            code |= 128;
        }
        let mut row = Row {
            id: key((PAD_USB, v["id"].as_u64())),
            pair: PAD_USB,
            name: label(v),
            kind: 3,
            code,
            native: code != 0,
            provider: if code != 0 { "Rust · HID" } else { "HID" }.into(),
            transport: match pad["cable"].as_bool() {
                Some(true) => "USB 有线",
                Some(false) => "2.4G 接收器",
                None => "USB / 2.4G",
            }
            .into(),
            ..Row::default()
        };
        // A reader without the container key is safe to associate only
        // with a single live device and a single current result.
        if row.code == 0 && devices.len() == 1 {
            let mut matches = doc["devices"]
                .as_array()
                .into_iter()
                .flatten()
                .filter(|d| ids(d) == PAD_USB)
                .filter_map(reader_row)
                .filter(|r| r.kind == 3 && r.code != 0);
            if let Some(r) = matches.next().filter(|_| matches.next().is_none()) {
                row.code = r.code;
                row.provider = r.provider;
                if row.name == "游戏手柄" && r.name == BH02 {
                    row.name = r.name;
                }
            }
        }
        out.push(row);
    }
    out
}

pub(super) fn hid_name(v: &Value) -> String {
    if bh02(&title(&v["name"])) {
        BH02.into()
    } else {
        title(&v["name"])
    }
}

pub(super) fn reconcile(list: &[Value], rows: &mut Vec<((u16, u16), Row)>) {
    // Bluetooth records may omit VID/PID. Bridge only a one-to-one name
    // match, retaining the same local device key if the battery disappears.
    let mut remove = Vec::new();
    for (idx, (_, r)) in rows.iter().enumerate() {
        if r.provider != "bluetooth" || r.kind != 3 {
            continue;
        }
        let same = |device: &Row| device.kind == 3 && device.name.eq_ignore_ascii_case(&r.name);
        if rows
            .iter()
            .filter(|(_, d)| d.provider == "bluetooth" && same(d))
            .count()
            != 1
        {
            continue;
        }
        let mut hid = rows
            .iter()
            .filter(|(_, d)| d.transport == "蓝牙" && d.provider == "HID" && same(d));
        if let Some((_, d)) = hid.next().filter(|_| hid.next().is_none()) {
            remove.push((idx, d.id));
        }
    }
    for (idx, id) in &remove {
        rows[*idx].1.id = *id;
    }
    rows.retain(|(_, r)| r.provider != "HID" || !remove.iter().any(|(_, id)| *id == r.id));

    // An IG_ collection is the XInput mirror. Never guess slot ownership
    // when there is another controller or multiple XInput slots.
    let mut pads = list.iter().filter(|d| d["kind"] == 3);
    let Some(d) = pads.next().filter(|_| pads.next().is_none()) else {
        return;
    };
    if d["xinput"] != true || (identity(d) != PAD_USB && hid_name(d) != BH02) {
        return;
    }
    let mut slots = rows.iter().filter(|(_, r)| r.provider == "xinput");
    let Some((_, slot)) = slots.next().filter(|_| slots.next().is_none()) else {
        return;
    };
    let tier = slot.code;
    let mut physical = rows
        .iter_mut()
        .filter(|(_, r)| r.kind == 3 && r.provider != "xinput");
    let Some((_, pad)) = physical.next().filter(|_| physical.next().is_none()) else {
        return;
    };
    if pad.pair != PAD_USB && pad.name != BH02 {
        return;
    }
    // USB XInput mirrors usually offer no percentage. Never fold a
    // different wireless controller into a USB device based on its slot.
    if tier != 0 {
        if d["bt"] != true {
            return;
        }
        if pad.code == 0 {
            pad.transport = format!(
                "蓝牙 · {}",
                match tier {
                    6 => "电量极低",
                    31 => "电量低",
                    66 => "电量中等",
                    101 => "电量高",
                    _ => "电量未知",
                }
            );
            pad.provider = "XInput · 档位估算".into();
        }
    }
    rows.retain(|(_, r)| r.provider != "xinput");
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pad(id: u64, model: &str) -> Value {
        json!({"vid":PAD_USB.0,"pid":PAD_USB.1,"id":id,"name":"XBOX 360 For Windows",
            "kind":3,"maker":"2.4G","xinput":true,"bt":false,
            "pad":{"model":model,"percent":100,"charging":false,"cable":true}})
    }
    fn xinput() -> Value {
        json!({"id":"slot","name":"Xbox 手柄","kind":"gamepad","provider":"xinput",
            "measurementState":"unknown","online":true,"percent":null})
    }

    #[test]
    fn bh02_cable_dongle_charging_and_unplug() {
        let mut d = pad(3, "ZJ-BLACK");
        let mut doc = json!({"devices":[xinput(),{"id":"hid","kind":"gamepad","name":"BIGBIG WON Controller",
            "provider":"bigbigwon","vendorId":PAD_USB.0,"productId":PAD_USB.1,"fresh":true,
            "online":true,"percent":12}]});
        let wired = merge(std::slice::from_ref(&d), vec![], &doc);
        assert_eq!(wired.len(), 1);
        let local = wired[0].id;
        assert_eq!(wired[0].name, BH02);
        assert_eq!(wired[0].transport, "USB 有线");
        assert_eq!(wired[0].code, 101);
        assert!(!wired[0].writable);
        d["pad"]["cable"] = json!(false);
        d["pad"]["charging"] = json!(true);
        d["pad"]["percent"] = json!(79);
        let rf = merge(std::slice::from_ref(&d), vec![], &Value::Null);
        assert_eq!(rf[0].id, local);
        assert_eq!(rf[0].transport, "2.4G 接收器");
        assert_eq!(rf[0].code, 80 | 128);
        d["pad"]["cable"] = Value::Null;
        d["pad"]["percent"] = Value::Null;
        let fallback = merge(std::slice::from_ref(&d), vec![], &doc);
        assert_eq!(fallback.len(), 1);
        assert_eq!(fallback[0].transport, "USB / 2.4G");
        assert_eq!((fallback[0].id, fallback[0].code), (local, 13));
        doc["devices"][1]["measurementState"] = json!("cached");
        let unavailable = merge(&[d], vec![], &doc);
        assert_eq!((unavailable[0].code, unavailable[0].id), (0, local));
        let idle = json!({"id":3,"name":"HID zkm","vid":PAD_IDLE.0,"pid":PAD_IDLE.1,"kind":3});
        let bad = json!({"devices":[{"id":"idle","kind":"gamepad","name":"BIGBIG WON","fresh":true,
            "vendorId":PAD_IDLE.0,"productId":PAD_IDLE.1,"online":true,"percent":20}]});
        assert!(merge(&[idle], vec![], &bad).is_empty());
        assert!(merge(&[], vec![], &Value::Null).is_empty());
    }

    #[test]
    fn shared_id_is_not_brand_or_slot_identity() {
        let other = pad(6, "ZJ-C1pro");
        let mut unknown = pad(8, "");
        unknown["pad"] = Value::Null;
        let rows = merge(&[pad(4, "ZJ-BLACK"), other, unknown], vec![], &Value::Null);
        assert_eq!(rows.len(), 3);
        assert_eq!(rows.iter().filter(|r| r.name == BH02).count(), 1);
        assert!(rows.iter().any(|r| r.name == "BIGBIG WON Rainbow 2 Pro"));
        assert!(rows.iter().any(|r| r.name == "游戏手柄" && r.code == 0));
        assert_ne!(rows[0].id, rows[1].id);
        let mut x = xinput();
        x["id"] = json!("slot2");
        let many = merge(
            &[pad(4, "ZJ-BLACK")],
            vec![],
            &json!({"devices":[xinput(),x]}),
        );
        assert_eq!(many.len(), 3);
    }

    #[test]
    fn bluetooth_uses_current_power_and_no_usb_brand_inference() {
        let d = json!({"vid":12,"pid":18,"id":8,"name":"Black Shark Dark Magician",
            "kind":3,"bt":true,"xinput":true});
        let mut bt = json!({"provider":"bluetooth","id":"bt",
            "name":"BH02","kind":"gamepad","measurementState":"current",
            "online":true,"percent":54,"transport":"Bluetooth"});
        let list = [d];
        let one = merge(&list, vec![], &json!({"devices":[bt,xinput()]}));
        assert_eq!(one.len(), 1);
        assert_eq!(one[0].name, BH02);
        assert_eq!(one[0].transport, "蓝牙");
        assert_eq!(one[0].code, 55);
        let lost = merge(&list, vec![], &Value::Null);
        assert_eq!(lost[0].id, one[0].id);
        assert_eq!(lost[0].code, 0);
        let mut x = xinput();
        x["approximate"] = json!(true);
        x["percent"] = json!(65);
        x["measurementState"] = json!("current");
        let mut unnamed = list[0].clone();
        unnamed["vid"] = json!(0);
        unnamed["pid"] = json!(0);
        let zero_ids = merge(&[unnamed], vec![], &json!({"devices":[x]}));
        assert_eq!(zero_ids.len(), 1);
        assert_eq!(zero_ids[0].name, BH02);
        let tiers = merge(&list, vec![], &json!({"devices":[x]}));
        assert_eq!(tiers.len(), 1);
        assert_eq!(tiers[0].code, 0);
        assert!(tiers[0].transport.contains("电量中等"));
        bt["connectionState"] = json!("disconnected");
        assert!(reader_row(&bt).is_none());
        bt["connectionState"] = json!("connected");
        bt["online"] = json!(false);
        assert!(merge(&[], vec![], &json!({"devices":[bt]})).is_empty());
        bt["online"] = json!(true);
        for (name, kind) in [
            ("Xbox Wireless Controller", "gamepad"),
            ("Razer BlackShark V2", "headset"),
            ("BH020", "gamepad"),
        ] {
            bt["name"] = json!(name);
            bt["kind"] = json!(kind);
            let item = reader_row(&bt).unwrap();
            assert_eq!(item.name, name);
        }
    }
}
