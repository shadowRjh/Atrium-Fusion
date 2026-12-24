//! Decoders for battery and DPI readings.
pub fn mouse_dpi(frame: &[u8]) -> Option<u16> {
    let [0, hi, lo, _, _, ..] = *frame else {
        return None;
    };
    let value = u16::from_be_bytes([hi, lo]);
    (50..=25600).contains(&value).then_some(value)
}
#[test]
fn mouse_dpi_never_uses_factory_default() {
    assert_eq!(mouse_dpi(&[0, 3, 32, 0, 0]), Some(800));
    assert_eq!(mouse_dpi(&[0, 0, 0, 3, 32]), None);
    assert_eq!(mouse_dpi(&[1, 3, 32, 0, 0]), None);
    assert_eq!(mouse_dpi(&[0, 3, 32]), None);
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Reading {
    pub percent: u8,
    pub charging: Option<bool>,
}
fn level(p: u8, charging: Option<bool>) -> Option<Reading> {
    (p <= 100).then_some(Reading {
        percent: p,
        charging,
    })
}
pub const NUT: [u8; 8] = [0, 0xaa, 0x10, 0x30, 0, 0, 0, 1];
pub const PAD: [u8; 5] = [0, 0xa5, 4, 4, 0xad];
pub fn keyboard(frame: &[u8]) -> Option<Reading> {
    if frame.len() != 65 || !frame.starts_with(&[0, 0x55, 0x10]) || frame[26] == 0 {
        return None;
    }
    level(frame[26], None)
}
// BH02 and several BIGBIG WON models share this USB interface. Only the
// status, model and link queries are allowed (padtune docs/PROTOCOL.md).
pub const PAD_USB: (u16, u16) = (0x413d, 0x2104);
pub const PAD_IDLE: (u16, u16) = (0x413d, 0x2106);
pub const PAD_MODEL: [u8; 5] = [0, 0xa5, 4, 0xe2, 0x8b];
pub const PAD_LINK: [u8; 5] = [0, 0xa5, 4, 0xfa, 0xa3];

fn pad_payload(frame: &[u8], cmd: u8) -> Option<&[u8]> {
    if frame.len() != 65 || !frame.starts_with(&[0, 0xa5]) || frame[3] != cmd {
        return None;
    }
    let n = frame[2] as usize;
    if !(5..=64).contains(&n) || frame[1..n].iter().copied().fold(0u8, u8::wrapping_add) != frame[n]
    {
        return None;
    }
    Some(&frame[4..n])
}
pub fn gamepad(frame: &[u8]) -> Option<Reading> {
    match *pad_payload(frame, 4)? {
        [p] => level(p, None),
        [p, state @ 0..=2] => level(p, Some(state == 1)),
        _ => None,
    }
}
pub fn pad_cable(frame: &[u8]) -> Option<bool> {
    match pad_payload(frame, 0xfa)? {
        [0] => Some(false),
        [1] => Some(true),
        _ => None,
    }
}
pub fn pad_model(frame: &[u8]) -> Option<&str> {
    let payload = pad_payload(frame, 0xe2)?;
    // Some firmware sends a three-byte version prefix. A trailing underscore
    // is padding. The checksum byte is never part of the marker.
    let text = match payload {
        [_, _, 0 | 1, rest @ ..] => rest,
        _ => payload,
    };
    let text = text.strip_suffix(&[0]).unwrap_or(text);
    let id = std::str::from_utf8(text).ok()?.trim_end_matches('_');
    (!id.is_empty()
        && id.len() <= 32
        && id
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, b'-' | b'_' | b'.')))
    .then_some(id)
}
pub fn headset(frame: &[u8]) -> Option<Reading> {
    match frame {
        [0x87, p @ 1..=100, ..] => level(*p, None),
        _ => None,
    }
}
pub fn mouse(data: &[u8], unified: bool) -> Option<Reading> {
    if data.len() < 3 {
        return None;
    }
    if unified {
        if data[0] == 0 && data[1] != 0 {
            return None;
        }
        level(
            data[0],
            match data[2] {
                1 | 2 => Some(true),
                3 => Some(matches!(data.get(3), Some(1 | 2))),
                0 => Some(false),
                _ => None,
            },
        )
    } else {
        if data[0] == 0 {
            return None;
        }
        level(
            data[0],
            match data[2] {
                0 => Some(false),
                1..=4 => Some(true),
                _ => None,
            },
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn keyboard_report_id_and_bounds() {
        let mut f = [0; 65];
        f[1..3].copy_from_slice(&[0x55, 0x10]);
        f[26] = 84;
        assert_eq!(keyboard(&f).unwrap().percent, 84);
        assert_eq!(keyboard(&f[..64]), None);
        f[26] = 101;
        assert_eq!(keyboard(&f), None);
        f[26] = 82;
        f[0] = 7;
        assert_eq!(keyboard(&f), None);
    }
    #[test]
    fn pad_length_checksum_state() {
        let mut f = [0; 65];
        f[..7].copy_from_slice(&[0, 0xa5, 6, 4, 63, 1, 0xef]);
        assert_eq!(gamepad(&f), level(63, Some(true)));
        f[5] = 0;
        assert_eq!(gamepad(&f), None);
        f[2] = 250;
        assert_eq!(gamepad(&f), None);
        f[..6].copy_from_slice(&[0, 0xa5, 5, 4, 0, 0xae]);
        assert_eq!(gamepad(&f), level(0, None));
    }
    #[test]
    fn bh02_model_link_and_power_are_independent() {
        // BH02 dongle sample, ferloom/Wireless-Device-Battery-Monitor,
        // src/drivers/bigbigwon.rs. The final ASCII 'F' is the checksum.
        let mut f = [0u8; 65];
        f[..17].copy_from_slice(&[
            0, 0xa5, 0x10, 0xe2, 0x18, 9, 1, 90, 74, 45, 66, 76, 65, 67, 75, 95, 70,
        ]);
        assert_eq!(pad_model(&f), Some("ZJ-BLACK"));
        assert_eq!(gamepad(&f), None);
        assert_eq!(pad_cable(&f), None);
        f[16] ^= 1;
        assert_eq!(pad_model(&f), None);
        f[..7].copy_from_slice(&[0, 0xa5, 6, 4, 79, 0, 0xfe]);
        assert_eq!(gamepad(&f), level(79, Some(false)));
        f[5] = 3;
        f[6] = 1;
        assert_eq!(gamepad(&f), None);
        for (flag, expected) in [(0, Some(false)), (1, Some(true)), (2, None)] {
            f[..6].copy_from_slice(&[0, 0xa5, 5, 0xfa, flag, 0xa4 + flag]);
            assert_eq!(pad_cable(&f), expected);
        }
        for n in [0, 3, 4, 65, 255] {
            f[2] = n;
            assert_eq!(pad_cable(&f), None);
            f[3] = 0xe2;
            assert_eq!(pad_model(&f), None);
            f[3] = 0xfa;
        }
    }
    #[test]
    fn invalid_headset_states() {
        for bad in [[0, 0], [0x87, 0], [0x87, 101], [0x88, 10]] {
            assert_eq!(headset(&bad), None);
        }
        assert_eq!(headset(&[0x87, 100]), level(100, None));
    }
    #[test]
    fn no_guessed_percentage() {
        assert_eq!(mouse(&[0, 4, 1], true), None);
        assert_eq!(mouse(&[71, 0, 0, 0], true), level(71, Some(false)));
        assert_eq!(mouse(&[100, 0, 3, 1], true), level(100, Some(true)));
        assert_eq!(mouse(&[100, 0, 3, 0], true), level(100, Some(false)));
    }
}
