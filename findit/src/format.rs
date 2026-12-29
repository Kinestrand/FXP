/// Format a byte count into a human-readable string (e.g., "1.42 MB").
pub fn format_size(bytes: u64) -> String {
    const UNITS: [&str; 5] = ["B", "KB", "MB", "GB", "TB"];
    if bytes < 1024 {
        return format!("{} B", bytes);
    }
    let mut val = bytes as f64;
    let mut idx = 0;
    while val >= 1024.0 && idx + 1 < UNITS.len() {
        val /= 1024.0;
        idx += 1;
    }
    format!("{:.2} {}", val, UNITS[idx])
}

/// Convert Unix timestamp (seconds since 1970-01-01 00:00:00 UTC) into
/// (year, month, day, hour, minute, second) in UTC using Howard Hinnant's algorithm.
pub fn unix_to_ymd_hms(secs: i64) -> (i32, u32, u32, u32, u32, u32) {
    let days = secs.div_euclid(86_400);
    let rem = secs.rem_euclid(86_400) as u32;
    let hour = rem / 3600;
    let minute = (rem % 3600) / 60;
    let second = rem % 60;

    let z = days + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = (z - era * 146_097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let y = yoe as i64 + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = y + if m <= 2 { 1 } else { 0 };

    (year as i32, m as u32, d as u32, hour, minute, second)
}

/// Convert a UTC civil date (YYYY, MM, DD) to Unix timestamp at 00:00:00 UTC.
pub fn ymd_to_unix(year: i32, month: u32, day: u32) -> Option<i64> {
    if !(1..=12).contains(&month) || !(1..=31).contains(&day) {
        return None;
    }
    let y = year as i64 - if month <= 2 { 1 } else { 0 };
    let era = if y >= 0 { y } else { y - 399 } / 400;
    let yoe = (y - era * 400) as u64;
    let m = month as u64;
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + day as u64 - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    let days = era * 146_097 + doe as i64 - 719_468;
    Some(days * 86_400)
}

/// Format a Unix timestamp as `YYYY-MM-DD HH:MM:SS UTC`, or `-` if <= 0.
pub fn format_timestamp_utc(secs: i64) -> String {
    if secs <= 0 {
        return "-".to_string();
    }
    let (y, m, d, hh, mm, ss) = unix_to_ymd_hms(secs);
    format!("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", y, m, d, hh, mm, ss)
}

/// Format a Unix timestamp as local time (`YYYY-MM-DD HH:MM`) on Windows, or UTC elsewhere.
pub fn format_timestamp_local(secs: i64) -> String {
    if secs <= 0 {
        return "-".to_string();
    }
    let adjusted = secs - local_bias_seconds();
    let (y, m, d, hh, mm, _) = unix_to_ymd_hms(adjusted);
    format!("{:04}-{:02}-{:02} {:02}:{:02}", y, m, d, hh, mm)
}

#[cfg(windows)]
fn local_bias_seconds() -> i64 {
    #[repr(C)]
    struct SystemTimeWin {
        year: u16,
        month: u16,
        day_of_week: u16,
        day: u16,
        hour: u16,
        minute: u16,
        second: u16,
        milliseconds: u16,
    }
    #[repr(C)]
    struct TimeZoneInformation {
        bias: i32,
        standard_name: [u16; 32],
        standard_date: SystemTimeWin,
        standard_bias: i32,
        daylight_name: [u16; 32],
        daylight_date: SystemTimeWin,
        daylight_bias: i32,
    }
    extern "system" {
        fn GetTimeZoneInformation(lpTimeZoneInformation: *mut TimeZoneInformation) -> u32;
    }
    let mut tzi = std::mem::MaybeUninit::<TimeZoneInformation>::zeroed();
    let id = unsafe { GetTimeZoneInformation(tzi.as_mut_ptr()) };
    let tzi = unsafe { tzi.assume_init() };
    let total_min = match id {
        2 => tzi.bias + tzi.daylight_bias, // TIME_ZONE_ID_DAYLIGHT
        1 => tzi.bias + tzi.standard_bias, // TIME_ZONE_ID_STANDARD
        _ => tzi.bias,
    };
    (total_min as i64) * 60
}

#[cfg(not(windows))]
fn local_bias_seconds() -> i64 {
    0
}
