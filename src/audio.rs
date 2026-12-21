//! Keep OS handles in Atrium. Selection and transactional role updates live here.
use std::ffi::c_void;
#[no_mangle]
pub extern "C" fn fusion_choose(count: u32, current: i32, requested: u32) -> i32 {
    if count == 0 || count > 1024 || requested > count {
        return -1;
    }
    if requested != 0 {
        return (requested - 1) as i32;
    }
    if current < 0 || current >= count as i32 {
        return 0;
    }
    (current + 1) % (count as i32)
}
fn switch_roles(mut endpoint: impl FnMut(u32, u32) -> bool) -> bool {
    for role in 0..3 {
        if !endpoint(role, 0) {
            return false;
        }
    }
    for role in 0..3 {
        if !endpoint(role, 1) {
            for prior in (0..role).rev() {
                endpoint(prior, 3);
            }
            return false;
        }
    }
    if (0..3).any(|r| !endpoint(r, 2)) {
        for role in (0..3).rev() {
            endpoint(role, 3);
        }
        return false;
    }
    true
}
type Op = extern "C" fn(*mut c_void, u32, u32) -> i32;
#[no_mangle]
pub extern "C" fn fusion_switch(context: *mut c_void, callback: Option<Op>) -> i32 {
    let Some(f) = callback else { return 0 };
    if context.is_null() {
        return 0;
    }
    i32::from(switch_roles(|role, op| f(context, role, op) != 0))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn cycle_and_explicit() {
        assert_eq!(fusion_choose(4, 3, 0), 0);
        assert_eq!(fusion_choose(3, -1, 0), 0);
        assert_eq!(fusion_choose(0, -1, 0), -1);
        assert_eq!(fusion_choose(4, 1, 3), 2);
        assert_eq!(fusion_choose(3, 2, 4), -1);
    }
    #[test]
    fn snapshot_failure_never_writes() {
        assert!(!switch_roles(|r, m| {
            assert_eq!(m, 0);
            r != 2
        }));
    }
    #[test]
    fn failed_switch_restores_changed_roles() {
        let mut calls = vec![];
        assert!(!switch_roles(|r, m| {
            calls.push((r, m));
            (r, m) != (2, 1)
        }));
        assert_eq!(&calls[6..], &[(1, 3), (0, 3)]);
    }
    #[test]
    fn failed_verification_restores_three() {
        let mut restored = vec![];
        assert!(!switch_roles(|r, m| {
            if m == 3 {
                restored.push(r)
            }
            (r, m) != (1, 2)
        }));
        assert_eq!(restored, vec![2, 1, 0]);
        assert!(switch_roles(|_, _| true));
    }
}
