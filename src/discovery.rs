//! The live inventory is replaced as a whole. No persisted name or sample
//! can create a device. Raw PnP identifiers never leave the worker pipeline.
use super::*;
#[path = "controllers.rs"]
mod controllers;
use crate::protocol::{PAD_IDLE, PAD_USB};
use serde_json::{json, Value};
use std::{
    hash::{Hash, Hasher},
    io::{BufRead, BufReader, Read, Write},
    process::Child,
};
pub const LIMIT: usize = 16;
const MODELS: [(u16, u16); 3] = [(0x046d, 0xc547), (0x0c45, 0xfef9), (0x39a5, 0x3ff1)];
pub(crate) fn hash<T: Hash>(v: &T) -> u64 {
    let mut h = std::collections::hash_map::DefaultHasher::new();
    v.hash(&mut h);
    h.finish()
}
#[link(name = "advapi32")]
extern "system" {
    fn RegGetValueW(
        key: isize,
        sub: *const u16,
        name: *const u16,
        flags: u32,
        kind: *mut u32,
        data: *mut u16,
        size: *mut u32,
    ) -> i32;
}
fn machine() -> u64 {
    static KEY: OnceLock<u64> = OnceLock::new();
    *KEY.get_or_init(|| {
        let wide = |s: &str| s.encode_utf16().chain([0]).collect::<Vec<_>>();
        let sub = wide(r"SOFTWARE\Microsoft\Cryptography");
        let name = wide("MachineGuid");
        let mut buf = [0u16; 128];
        let mut size = 256u32;
        let rc = unsafe {
            RegGetValueW(
                -2147483646,
                sub.as_ptr(),
                name.as_ptr(),
                2,
                std::ptr::null_mut(),
                buf.as_mut_ptr(),
                &mut size,
            )
        };
        if rc == 0 && size > 2 {
            hash(&buf)
        } else {
            hash(&std::env::var_os("COMPUTERNAME"))
        }
    })
}
fn key(identity: impl Hash) -> u64 {
    hash(&(machine(), identity))
}

#[derive(Default, Clone, Debug)]
pub struct Row {
    pub id: u64,
    pub kind: u32,
    pub name: String,
    pub transport: String,
    pub provider: String,
    pub code: u8,
    pub dpi: u32,
    pub writable: bool,
    pub stages: Vec<u32>,
    pub native: bool,
    pub reader_id: String,
    pub pair: (u16, u16),
}
fn title(v: &Value) -> String {
    v.as_str()
        .unwrap_or("")
        .trim()
        .chars()
        .filter(|c| !c.is_control())
        .take(58)
        .collect()
}
fn encoded(v: &Value) -> u8 {
    v.as_u64().filter(|n| *n <= 100).map_or(0, |n| n as u8 + 1)
}
fn number(v: &Value) -> u32 {
    v.as_u64().filter(|n| (50..=25600).contains(n)).unwrap_or(0) as u32
}
fn ids(v: &Value) -> (u16, u16) {
    let id = |name: &str| {
        v[name]
            .as_u64()
            .and_then(|n| n.try_into().ok())
            .unwrap_or(0)
    };
    (id("vendorId"), id("productId"))
}
fn kind(v: &Value) -> u32 {
    match v.as_str().unwrap_or("") {
        "mouse" => 0,
        "keyboard" => 1,
        "headset" | "headphones" | "earbuds" => 2,
        "gamepad" | "controller" => 3,
        _ => 4,
    }
}
fn reader_row(d: &Value) -> Option<Row> {
    let name = title(&d["name"]);
    let reader_id = title(&d["id"]);
    if name.is_empty()
        || reader_id.is_empty()
        || ids(d) == PAD_IDLE
        || d["online"] != true
        || d["measurementState"] == "cached"
        || !(d["fresh"] == true
            || d["measurementState"] == "current"
            || (d["measurementState"] == "unknown" && d["percent"].is_null()))
        || matches!(
            d["connectionState"].as_str(),
            Some("offline" | "disconnected")
        )
    {
        return None;
    }
    let mut code = encoded(&d["percent"]);
    if code != 0 && d["charging"] == true {
        code |= 128
    }
    let k = kind(&d["kind"]);
    let spec = &d["dpi"];
    let dpi = if k == 0 && spec["supported"] == true {
        number(&spec["current"])
    } else {
        0
    };
    let writable = dpi != 0
        && spec["canSet"] == true
        && spec["targetToken"].as_str().is_some_and(|v| v.len() == 64);
    let stages = spec["stages"]
        .as_array()
        .into_iter()
        .flatten()
        .map(number)
        .filter(|&n| n != 0)
        .take(8)
        .collect();
    let mut row = Row {
        id: key((&reader_id, ids(d))),
        name,
        kind: k,
        code,
        dpi,
        writable,
        stages,
        reader_id,
        pair: ids(d),
        transport: title(&d["transport"]),
        provider: title(&d["provider"]),
        native: false,
    };
    controllers::normalize_reader(&mut row, d["approximate"] == true);
    Some(row)
}
fn valid(doc: &Value) -> bool {
    doc["schema"] == 2
        && doc["complete"] == true
        && doc["ready"] == true
        && doc["devices"].is_array()
        && doc["error"].is_null()
}
fn worker(mut cmd: Command) -> Option<Child> {
    cmd.stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .creation_flags(0x08000000)
        .spawn()
        .ok()
}
// Drain stdout concurrently: inventories can exceed the anonymous pipe buffer.
// A missing, truncated or timed-out response is never interpreted as 0 percent.
fn run<T: Send + 'static>(
    cmd: Command,
    seconds: u64,
    work: impl FnOnce(std::process::ChildStdout, std::process::ChildStdin) -> Option<T> + Send + 'static,
) -> Option<T> {
    let mut child = worker(cmd)?;
    let output = child.stdout.take()?;
    let input = child.stdin.take()?;
    let task = thread::spawn(move || work(output, input));
    let end = Instant::now() + Duration::from_secs(seconds);
    loop {
        match child.try_wait() {
            Ok(Some(s)) if s.success() => return task.join().ok()?,
            Ok(None) if Instant::now() < end && !PAUSED.load(Ordering::Acquire) => {
                thread::sleep(Duration::from_millis(30))
            }
            _ => {
                let _ = child.kill();
                let _ = child.wait();
                return None;
            }
        }
    }
}
fn capture(cmd: Command, seconds: u64) -> Option<Value> {
    run(cmd, seconds, |out, input| {
        drop(input);
        let mut buf = Vec::new();
        out.take(2_097_153).read_to_end(&mut buf).ok()?;
        if buf.len() > 2_097_152 {
            return None;
        }
        serde_json::from_slice(&buf).ok()
    })
}
fn reader() -> Option<Command> {
    let dir = std::env::current_exe()
        .ok()?
        .parent()?
        .join("Readers/MyFinder/engine");
    let exe = dir.join("runtime/python.exe");
    if !exe.is_file() || !dir.join("server.py").is_file() {
        return None;
    }
    let mut cmd = Command::new(exe);
    cmd.current_dir(&dir).args(["-B", "server.py"]);
    Some(cmd)
}
fn external() -> Option<Value> {
    let mut cmd = reader()?;
    cmd.arg("--once");
    capture(cmd, 12).filter(valid)
}
fn query() -> Option<Value> {
    let mut cmd = Command::new(std::env::current_exe().ok()?);
    cmd.arg("--fusion-inventory");
    capture(cmd, 3)
}
fn read_packet(r: &mut impl BufRead, request: u32) -> Option<Value> {
    for _ in 0..128 {
        let mut line = Vec::new();
        r.take(2097153).read_until(b'\n', &mut line).ok()?;
        if line.is_empty() || line.len() > 2097152 {
            return None;
        }
        let doc: Value = serde_json::from_slice(&line).ok()?;
        if doc["requestId"] == request && valid(&doc) {
            return Some(doc);
        }
    }
    None
}
// Re-discover in the same short session that issues the change. Never pass an
// old token to another reader, or repeat a write after an uncertain reply.
pub fn change(row: Row, target: u32, expected: u32) -> Option<u32> {
    run(reader()?, 14, move |out, mut input| {
        let mut r = BufReader::new(out);
        writeln!(input,"{}",json!({"command":"poll","readDpi":true,"requestId":1,"generation":1,"parkEmptyReaders":true})).ok()?;
        let doc = read_packet(&mut r, 1)?;
        let device = doc["devices"]
            .as_array()?
            .iter()
            .find(|v| v["id"] == row.reader_id)?;
        let fresh = reader_row(device)?;
        if fresh.id != key((&row.reader_id, row.pair)) || fresh.dpi == 0 {
            return None;
        }
        if target == 0 {
            return Some(fresh.dpi);
        }
        if fresh.dpi != expected {
            return Some(2 << 16 | fresh.dpi);
        }
        let spec = &device["dpi"];
        let mode = if fresh.stages.contains(&target) {
            "stage"
        } else if spec["canEditValue"] == true {
            "value"
        } else {
            return Some(3 << 16);
        };
        if !fresh.writable || PAUSED.load(Ordering::Acquire) {
            return None;
        }
        writeln!(input,"{}",json!({"command":"set_dpi","requestId":2,"generation":1,
          "deviceId":row.reader_id,"targetToken":spec["targetToken"],"expectedDpi":expected,"mode":mode,"dpi":target})).ok()?;
        let reply = read_packet(&mut r, 2)?;
        let result = &reply["dpiResult"];
        let dpi = number(&result["confirmedDpi"]);
        Some(
            if result["deviceId"] == row.reader_id && result["success"] == true && dpi == target {
                dpi
            } else {
                4 << 16
            },
        )
    })
}

fn identity(v: &Value) -> (u16, u16) {
    (
        v["vid"].as_u64().unwrap_or(0) as u16,
        v["pid"].as_u64().unwrap_or(0) as u16,
    )
}
fn generic(v: &Value) -> Option<Row> {
    let (vid, pid) = identity(v);
    let k = v["kind"].as_u64()? as u32;
    let name = if k == 3 {
        controllers::hid_name(v)
    } else {
        title(&v["name"])
    };
    let galaxy = v["galaxy"] == true;
    if (vid, pid) == PAD_IDLE
        || ((vid, pid) == PAD_USB && v["bt"] != true)
        || !matches!(k, 0 | 1 | 3)
        || name.is_empty()
        || name.to_ascii_lowercase().contains("virtual")
    {
        return None;
    }
    let code = if galaxy { encoded(&v["percent"]) } else { 0 };
    Some(Row {
        id: key((vid, pid, v["id"].as_u64()?)),
        pair: (vid, pid),
        kind: k,
        name,
        code,
        transport: if v["bt"] == true {
            "蓝牙"
        } else {
            "USB / 2.4G"
        }
        .into(),
        provider: if code != 0 { "Galaxy · Sonix" } else { "HID" }.into(),
        ..Row::default()
    })
}
fn merge(list: &[Value], mut rows: Vec<((u16, u16), Row)>, doc: &Value) -> Vec<Row> {
    rows.extend(
        controllers::usb(list, doc)
            .into_iter()
            .map(|r| (PAD_USB, r)),
    );
    let native: Vec<_> = rows.iter().map(|(pair, _)| *pair).collect();
    for d in doc["devices"].as_array().into_iter().flatten() {
        let pair = ids(d);
        if native.contains(&pair)
            || (pair == PAD_USB && !list.iter().any(|v| identity(v) == PAD_USB))
        {
            continue;
        }
        if let Some(mut item) = reader_row(d) {
            if rows.iter().any(|(_, r)| r.id == item.id) {
                continue;
            }
            // (0,0) is shared by system-only sources such as XInput and
            // Bluetooth. It is not evidence for associating a HID container.
            let mut candidates = list
                .iter()
                .filter(|v| pair != (0, 0) && identity(v) == pair);
            if let Some(v) = candidates.next().filter(|_| candidates.next().is_none()) {
                // Stable key even if a later poll can only read the HID collection.
                // Multi-unit receivers keep their own provider identities.
                if doc["devices"]
                    .as_array()
                    .is_some_and(|a| a.iter().filter(|d| ids(d) == pair).count() == 1)
                    && !MODELS.contains(&pair)
                    && generic(v).is_some()
                    && matches!(item.kind, 1 | 3)
                {
                    item.id = key((pair.0, pair.1, v["id"].as_u64().unwrap_or_default()));
                }
                if MODELS.contains(&pair)
                    && [
                        (0, "G502 X LIGHTSPEED"),
                        (1, "WEIKAV NUT75"),
                        (2, "Misiom Alpha Pro"),
                    ]
                    .iter()
                    .any(|&(i, label)| MODELS[i] == pair && item.name.eq_ignore_ascii_case(label))
                {
                    item.id = key((pair, v["id"].as_u64()));
                }
                if v["galaxy"] == true && item.kind == 1 {
                    item.name = title(&v["name"]);
                    if item.code == 0 {
                        item.code = encoded(&v["percent"])
                    }
                }
            }
            rows.push((pair, item));
        }
    }
    let covered: Vec<_> = rows.iter().map(|(pair, _)| *pair).collect();
    for v in list {
        let pair = identity(v);
        if (pair != (0, 0) && covered.contains(&pair)) || MODELS.contains(&pair) {
            continue;
        }
        if let Some(item) = generic(v) {
            if !rows.iter().any(|(_, r)| r.id == item.id) {
                rows.push((pair, item))
            }
        }
    }
    // Composite HID devices often expose both mouse and keyboard collections.
    // Use the reader's inferred class only when it can be tied to one present
    // physical unit, never for generic motherboards, lights or audio controls.
    for d in doc["unadapted"].as_array().into_iter().flatten() {
        let pair = ids(d);
        if rows.iter().any(|(p, _)| *p == pair) || MODELS.contains(&pair) {
            continue;
        }
        let mut candidates = list.iter().filter(|v| identity(v) == pair);
        let Some(v) = candidates.next().filter(|_| candidates.next().is_none()) else {
            continue;
        };
        let k = kind(&d["inferredKind"]);
        if !matches!(k, 0 | 1 | 3) {
            continue;
        }
        let mut item = (*v).clone();
        item["kind"] = json!(k);
        if title(&d["product"]).is_empty() {
            continue;
        }
        item["name"] = d["product"].clone();
        if let Some(row) = generic(&item) {
            rows.push((pair, row))
        }
    }
    controllers::reconcile(list, &mut rows);
    let mut out: Vec<_> = rows.into_iter().map(|(_, r)| r).collect();
    out.sort_by_key(|r| (r.code == 0, r.kind, !r.writable, r.id));
    out.truncate(LIMIT);
    out
}
#[derive(Default)]
pub struct Scanner {
    topology: Option<u64>,
    needs_reader: bool,
    last_full: Option<Instant>,
}
impl Scanner {
    pub fn scan(&mut self, force: bool) -> (Vec<Row>, bool) {
        let inv = query().unwrap_or_default();
        let list = inv["items"].as_array().map(Vec::as_slice).unwrap_or(&[]);
        let topology = inv["topology"].as_u64();
        let mut base = vec![];
        for (i, pair) in MODELS.into_iter().enumerate() {
            if PAUSED.load(Ordering::Acquire) {
                return (vec![], false);
            }
            let mut matched = list.iter().filter(|v| identity(v) == pair);
            let dev = matched.next();
            if matched.next().is_some() || (dev.is_none() && i != 2 && topology.is_some()) {
                continue;
            }
            if let Some((code, dpi)) = poll_device(i) {
                let name = ["G502 X LIGHTSPEED", "WEIKAV NUT75", "Misiom Alpha Pro"][i];
                let id = key((pair, dev.and_then(|d| d["id"].as_u64())));
                base.push((
                    pair,
                    Row {
                        id,
                        kind: i as u32,
                        code,
                        dpi: dpi.into(),
                        native: true,
                        writable: dpi != 0,
                        name: name.into(),
                        provider: "Rust".into(),
                        transport: "USB / 2.4G".into(),
                        ..Row::default()
                    },
                ))
            }
        }
        let broad = force
            || self.needs_reader
            || topology.is_none()
            || topology != self.topology
            || list.iter().any(|v| {
                (identity(v) == PAD_USB && encoded(&v["pad"]["percent"]) == 0)
                    || MODELS.contains(&identity(v))
                        && !base.iter().any(|(id, _)| *id == identity(v))
            })
            || self
                .last_full
                .is_none_or(|t| t.elapsed() >= Duration::from_secs(600));
        self.topology = topology;
        let mut failed = false;
        let doc = if broad && !PAUSED.load(Ordering::Acquire) {
            match external() {
                Some(doc) => {
                    self.last_full = Some(Instant::now());
                    doc
                }
                None => {
                    failed = true;
                    Value::Null
                }
            }
        } else {
            Value::Null
        };
        let rows = merge(list, base, &doc);
        if broad {
            self.needs_reader = failed
                || rows
                    .iter()
                    .any(|r| !r.native && r.provider != "Galaxy · Sonix")
                || list.iter().any(|v| v["bt"] == true)
                || doc["devices"].as_array().is_some_and(|devices| {
                    devices.iter().any(|d| {
                        !MODELS.contains(&ids(d))
                            && ids(d) != PAD_USB
                            && ids(d) != PAD_IDLE
                            && d["provider"] != "xinput"
                    })
                });
        }
        (rows, failed)
    }
}

pub fn native_target(id: u64) -> bool {
    let inv = hardware::inventory(false);
    let Some(items) = inv["items"].as_array() else {
        return false;
    };
    let mut candidates = items.iter().filter(|d| identity(d) == MODELS[0]);
    let Some(row) = candidates.next() else {
        return false;
    };
    candidates.next().is_none() && key((MODELS[0], row["id"].as_u64())) == id
}

#[cfg(test)]
mod tests {
    use super::*;
    fn dev(id: &str, name: &str, kind: &str, p: u8) -> Value {
        json!({"id":id,"name":name,"kind":kind,"fresh":true,"online":true,
            "percent":p,"vendorId":0x3554,"productId":0xf517,"provider":"pulsar","transport":"USB / 2.4G"})
    }
    #[test]
    fn two_hosts_unplug_and_replug() {
        let one = dev("one", "EWEADN 8K", "mouse", 89);
        let other = dev("two", "VTER Galaxy 80", "keyboard", 54);
        let first = merge(&[], vec![], &json!({"devices":[one]}));
        let second = merge(&[], vec![], &json!({"devices":[other]}));
        assert_eq!(first.len(), 1);
        assert_eq!(second.len(), 1);
        assert_ne!(first[0].id, second[0].id);
        assert_eq!(second[0].kind, 1);
        assert_eq!(second[0].dpi, 0);
        assert_eq!(second[0].name, "VTER Galaxy 80");
        assert!(merge(&[], vec![], &json!({"devices":[]})).is_empty());
        let again = merge(&[], vec![], &json!({"devices":[one,one]}));
        assert_eq!(again.len(), 1);
        assert_eq!(first[0].id, again[0].id);
    }
    #[test]
    fn identity_and_capacity_are_not_model_or_slot() {
        let list = (0..9)
            .map(|n| dev(&n.to_string(), "same", "mouse", n))
            .collect::<Vec<_>>();
        let rows = merge(&[], vec![], &json!({"devices":list}));
        assert_eq!(rows.len(), 9);
        assert_eq!(
            rows.iter()
                .map(|r| r.id)
                .collect::<std::collections::HashSet<_>>()
                .len(),
            9
        );
        assert!(rows.iter().all(|r| !r.writable));
        assert!(rows.iter().any(|r| r.code == 1));
    }
    #[test]
    fn offline_unknown_zero_and_identity_bound_dpi() {
        let mut m = dev("id", "EWEADN 8K", "mouse", 0);
        m["charging"] = json!(true);
        m["dpi"] = json!({"supported":true,"canSet":true,"current":800});
        let r = reader_row(&m).unwrap();
        assert_eq!(r.code, 129);
        assert!(!r.writable);
        assert_eq!(r.dpi, 800);
        m["dpi"]["targetToken"] = json!("a".repeat(64));
        assert!(reader_row(&m).unwrap().writable);
        m["kind"] = json!("keyboard");
        assert_eq!(reader_row(&m).unwrap().dpi, 0);
        for invalid in [
            json!(-1),
            json!(101),
            Value::Null,
            json!(false),
            json!("64"),
        ] {
            m["percent"] = invalid;
            assert_eq!(reader_row(&m).unwrap().code, 0);
        }
        m["online"] = json!(false);
        assert!(reader_row(&m).is_none());
        m["online"] = json!(true);
        m["fresh"] = json!(false);
        assert!(reader_row(&m).is_none());
        m["measurementState"] = json!("current");
        m["provider"] = json!("bluetooth");
        m["percent"] = json!(58);
        m["charging"] = Value::Null;
        assert_eq!(reader_row(&m).unwrap().code, 59);
        m["measurementState"] = json!("cached");
        assert!(reader_row(&m).is_none());
    }
    #[test]
    fn galaxy_merge_no_fabricated_battery() {
        let mut hid = json!({"vid":0x05ac,"pid":0x024f,"id":12,"kind":1,"galaxy":true,"name":"VTER Galaxy80","bt":false});
        let a = merge(&[hid.clone()], vec![], &Value::Null);
        assert_eq!(a.len(), 1);
        assert_eq!(a[0].code, 0);
        hid["percent"] = json!(74);
        let mut d = dev("id", "receiver", "keyboard", 72);
        d["vendorId"] = hid["vid"].clone();
        d["productId"] = hid["pid"].clone();
        let b = merge(&[hid.clone()], vec![], &json!({"devices":[d]}));
        assert_eq!(b.len(), 1);
        assert_eq!(b[0].name, "VTER Galaxy80");
        assert_eq!(b[0].code, 73);
        assert_eq!(a[0].id, b[0].id);
        let c = merge(&[hid], vec![], &Value::Null);
        assert_eq!(c[0].code, 75);
        assert_eq!(b[0].id, c[0].id);
    }
    #[test]
    fn composite_requires_a_current_interface() {
        let doc = json!({"unadapted":[{"vendorId":1452,"productId":591,"product":"2.4G Dongle","inferredKind":"keyboard"}]});
        assert!(merge(&[], vec![], &doc).is_empty());
        let hid = json!({"vid":1452,"pid":591,"id":29,"kind":4});
        let result = merge(&[hid], vec![], &doc);
        assert_eq!(result.len(), 1);
        assert_eq!((result[0].kind, result[0].code), (1, 0));
        assert_ne!(result[0].name, "VTER Galaxy80");
    }
    #[test]
    fn reject_wrong_request_and_incomplete_read() {
        assert!(!valid(
            &json!({"schema":2,"devices":[],"complete":false,"ready":true})
        ));
        let doc = json!({"schema":2,"devices":[],"ready":true,"complete":true,"requestId":1});
        let mut lines = std::io::Cursor::new(format!("{doc}\n"));
        assert!(read_packet(&mut lines, 2).is_none());
    }
}
