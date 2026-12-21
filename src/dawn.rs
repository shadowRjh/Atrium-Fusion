//! Geometry and input for the native DawnUI-style volume control, in logical pixels.
//! The renderer owns its brush. No allocation or background animation is needed.
const BARS: usize = 24;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Bar {
    left: f32,
    top: f32,
    right: f32,
    bottom: f32,
    fill: f32,
}

#[repr(C)]
pub struct Meter {
    bars: [Bar; BARS],
}

#[no_mangle]
pub extern "C" fn fusion_meter(
    left: f32,
    right: f32,
    middle: f32,
    height: f32,
    percent: i32,
) -> Meter {
    let mut meter = Meter {
        bars: [Bar::default(); BARS],
    };
    if ![left, right, middle, height].iter().all(|x| x.is_finite())
        || right - left < 2.0 * BARS as f32
        || height < 2.0
    {
        return meter;
    }
    let step = (right - left) / BARS as f32;
    let gap = (step * 0.35).min(2.5);
    let lit = percent.clamp(0, 100) as f32 * BARS as f32 / 100.0;
    for (i, bar) in meter.bars.iter_mut().enumerate() {
        let t = i as f32 / (BARS - 1) as f32;
        let x = left + i as f32 * step;
        let h = height * (0.30 + t * 0.70);
        let bottom = middle + height * 0.5;
        *bar = Bar {
            left: x + gap * 0.5,
            top: bottom - h,
            right: x + step - gap * 0.5,
            bottom,
            fill: (lit - i as f32).clamp(0.0, 1.0),
        };
    }
    meter
}

#[no_mangle]
pub extern "C" fn fusion_meter_value(left: f32, right: f32, x: f32) -> i32 {
    if right <= left || ![left, right, x].iter().all(|v| v.is_finite()) {
        return -1;
    }
    (((x - left) / (right - left)).clamp(0.0, 1.0) * 100.0).round() as i32
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bounded_meter_tracks_the_real_value() {
        for p in -1..=101 {
            let m = fusion_meter(70., 212., 30., 19., p);
            let sum: f32 = m.bars.iter().map(|b| b.fill).sum();
            assert!((sum - p.clamp(0, 100) as f32 * 0.24).abs() < 0.001);
            assert!(m
                .bars
                .iter()
                .all(|b| b.left >= 70. && b.right <= 212. && b.top < b.bottom && b.bottom <= 39.5));
            assert!(m
                .bars
                .windows(2)
                .all(|a| a[0].right < a[1].left && a[0].top > a[1].top && a[0].fill >= a[1].fill));
        }
    }

    #[test]
    fn drag_limits_and_invalid_geometry() {
        assert_eq!(fusion_meter_value(80., 220., 12.), 0);
        assert_eq!(fusion_meter_value(80., 220., 150.), 50);
        assert_eq!(fusion_meter_value(80., 220., 260.), 100);
        assert_eq!(fusion_meter_value(80., 80., 80.), -1);
        assert_eq!(fusion_meter_value(80., 220., f32::NAN), -1);
        for p in 0..=100 {
            assert_eq!(fusion_meter_value(10., 167., 10. + 1.57 * p as f32), p);
        }
    }
}
