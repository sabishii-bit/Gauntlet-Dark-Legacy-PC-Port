//! Times as the launcher's state files record them: a UTC date and time of day to the second,
//! written `YYYY-MM-DDTHH:MM:SSZ` as RFC 3339 writes one, so that every reader, people included,
//! reads the same moment wherever the file was written.

use std::time::{SystemTime, UNIX_EPOCH};

/// The last second a time is written for, 9999-12-31T23:59:59Z, in seconds since the Unix epoch:
/// the last a year of four digits reaches. A later clock is written as this second.
pub(crate) const MAX_UTC_SECONDS: u64 = 253_402_300_799;

/// The year the Unix epoch falls in, at its first second.
const EPOCH_YEAR: u64 = 1970;

/// The seconds of a day: UTC as the system's clock counts it, without leap seconds.
const SECONDS_PER_DAY: u64 = 86_400;

/// The seconds of an hour.
const SECONDS_PER_HOUR: u64 = 3_600;

/// The seconds of a minute.
const SECONDS_PER_MINUTE: u64 = 60;

/// The hours of a day.
const HOURS_PER_DAY: u64 = 24;

/// The minutes of an hour.
const MINUTES_PER_HOUR: u64 = 60;

/// The months of a year.
const MONTHS_PER_YEAR: u64 = 12;

/// The month of a leap day.
const FEBRUARY: u64 = 2;

/// The days of each month of a year that is not a leap year, January first.
const MONTH_DAYS: [u64; 12] = [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31];

/// How many digits the year takes.
const YEAR_DIGITS: usize = 4;

/// How many digits each field of a time after the year takes.
const FIELD_DIGITS: usize = 2;

/// The fields of a time as it is written, in their order: how many digits each takes, and the
/// character that follows it.
const FIELDS: [(usize, u8); 6] = [
    (YEAR_DIGITS, b'-'),
    (FIELD_DIGITS, b'-'),
    (FIELD_DIGITS, b'T'),
    (FIELD_DIGITS, b':'),
    (FIELD_DIGITS, b':'),
    (FIELD_DIGITS, b'Z'),
];

/// `time` as the launcher's state files record a time: UTC to the second, the part of a second
/// past it dropped. A time before the Unix epoch is written as the epoch, and one past the last
/// second a year of four digits reaches as that second, 9999-12-31T23:59:59Z, so that a clock set
/// far wrong still gives a time every reader takes.
pub fn utc_text(time: SystemTime) -> String {
    let seconds = time
        .duration_since(UNIX_EPOCH)
        .map_or(0, |since| since.as_secs())
        .min(MAX_UTC_SECONDS);
    let mut days = seconds / SECONDS_PER_DAY;
    let mut year = EPOCH_YEAR;
    while days >= days_in_year(year) {
        days -= days_in_year(year);
        year += 1;
    }
    let mut month = 1;
    while days >= days_in_month(year, month) {
        days -= days_in_month(year, month);
        month += 1;
    }
    let day = days + 1;
    let of_day = seconds % SECONDS_PER_DAY;
    let hour = of_day / SECONDS_PER_HOUR;
    let minute = of_day % SECONDS_PER_HOUR / SECONDS_PER_MINUTE;
    let second = of_day % SECONDS_PER_MINUTE;
    format!("{year:04}-{month:02}-{day:02}T{hour:02}:{minute:02}:{second:02}Z")
}

/// Whether `text` is a time as [`utc_text`] writes one: exactly `YYYY-MM-DDTHH:MM:SSZ`, its
/// letters in upper case and no offset but `Z`, of a date the Gregorian calendar has and a time
/// of day with no leap second.
pub(crate) fn is_utc_text(text: &str) -> bool {
    let mut rest = text.as_bytes();
    let mut values = [0; FIELDS.len()];
    for ((digits, after), value) in FIELDS.into_iter().zip(&mut values) {
        let Some((number, tail)) = leading_number(rest, digits) else {
            return false;
        };
        let Some((&separator, tail)) = tail.split_first() else {
            return false;
        };
        if separator != after {
            return false;
        }
        *value = number;
        rest = tail;
    }
    let [year, month, day, hour, minute, second] = values;
    rest.is_empty()
        && (1..=MONTHS_PER_YEAR).contains(&month)
        && (1..=days_in_month(year, month)).contains(&day)
        && hour < HOURS_PER_DAY
        && minute < MINUTES_PER_HOUR
        && second < SECONDS_PER_MINUTE
}

/// The number the first `digits` bytes of `bytes` write in decimal, and the bytes after them;
/// `None` unless every one of them is an ASCII digit, so that no sign is taken.
fn leading_number(bytes: &[u8], digits: usize) -> Option<(u64, &[u8])> {
    let (number, rest) = bytes.split_at_checked(digits)?;
    if !number.iter().all(u8::is_ascii_digit) {
        return None;
    }
    let value = std::str::from_utf8(number).ok()?.parse().ok()?;
    Some((value, rest))
}

/// Whether `year` is a leap year by the Gregorian rule: every fourth year, but not a century's
/// unless it is every fourth century's.
fn is_leap_year(year: u64) -> bool {
    year.is_multiple_of(4) && (!year.is_multiple_of(100) || year.is_multiple_of(400))
}

/// The days of `year`.
fn days_in_year(year: u64) -> u64 {
    (1..=MONTHS_PER_YEAR)
        .map(|month| days_in_month(year, month))
        .sum()
}

/// The days of the month `month`, from 1 for January, of `year`; none for a month no year has.
fn days_in_month(year: u64, month: u64) -> u64 {
    let Some(&days) = usize::try_from(month)
        .ok()
        .and_then(|month| month.checked_sub(1))
        .and_then(|index| MONTH_DAYS.get(index))
    else {
        return 0;
    };
    days + u64::from(month == FEBRUARY && is_leap_year(year))
}

#[cfg(test)]
mod tests {
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    use super::{MAX_UTC_SECONDS, SECONDS_PER_DAY, is_utc_text, utc_text};

    /// The days since the Unix epoch at the first second of 2024, a leap year.
    const FIRST_DAY_OF_2024: u64 = 19_723;

    /// The days of 2024 and of 2025 together.
    const DAYS_OF_2024_AND_2025: u64 = 366 + 365;

    /// The time `seconds` after the Unix epoch.
    fn at(seconds: u64) -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(seconds)
    }

    #[test]
    fn times_are_written_as_rfc_3339() {
        for (seconds, written) in [
            (0, "1970-01-01T00:00:00Z"),
            (951_782_400, "2000-02-29T00:00:00Z"),
            (1_796_119_384, "2026-12-01T10:03:04Z"),
            (MAX_UTC_SECONDS, "9999-12-31T23:59:59Z"),
        ] {
            assert_eq!(utc_text(at(seconds)), written, "{seconds}");
            assert!(is_utc_text(written), "{written}");
        }
        // The part of a second past it is dropped.
        let later = at(1_796_119_384) + Duration::from_millis(999);
        assert_eq!(utc_text(later), "2026-12-01T10:03:04Z");
        // A clock set before the epoch, or past the last second a year of four digits reaches, is
        // written as the nearest time that can be written.
        let before = UNIX_EPOCH - Duration::from_secs(1);
        assert_eq!(utc_text(before), "1970-01-01T00:00:00Z");
        assert_eq!(utc_text(at(MAX_UTC_SECONDS + 1)), "9999-12-31T23:59:59Z");
        assert_eq!(utc_text(at(MAX_UTC_SECONDS * 2)), "9999-12-31T23:59:59Z");
    }

    #[test]
    fn every_day_of_a_leap_year_and_the_year_after_is_written() {
        // Each day of 2024, a leap year, and of 2025, at its first and last second, reads as a
        // time and follows the day before it, as times written so order as text.
        let mut previous = String::new();
        for day in FIRST_DAY_OF_2024..FIRST_DAY_OF_2024 + DAYS_OF_2024_AND_2025 {
            let first = day * SECONDS_PER_DAY;
            for seconds in [first, first + SECONDS_PER_DAY - 1] {
                let written = utc_text(at(seconds));
                assert!(is_utc_text(&written), "{written}");
                assert!(written > previous, "{written} after {previous}");
                previous = written;
            }
        }
        let first = utc_text(at(FIRST_DAY_OF_2024 * SECONDS_PER_DAY));
        assert_eq!(first, "2024-01-01T00:00:00Z");
        assert_eq!(previous, "2025-12-31T23:59:59Z");
    }

    #[test]
    fn only_that_form_is_a_time() {
        for refused in [
            "2026-02-29T00:00:00Z",
            "2026-13-01T00:00:00Z",
            "2026-00-01T00:00:00Z",
            "2026-12-00T00:00:00Z",
            "2026-04-31T00:00:00Z",
            "1900-02-29T00:00:00Z",
            "2026-12-01T10:03:04+00:00",
            "2026-12-01t10:03:04z",
            "2026-12-01 10:03:04Z",
            "2026-12-01T24:00:00Z",
            "2026-12-01T10:60:00Z",
            "2026-12-01T10:03:60Z",
            "2026-12-01T10:03:04.5Z",
            "2026-12-01T10:03:04",
            "2026-12-01T10:03:04ZZ",
            "+2026-12-01T10:03:04Z",
            "26-12-01T10:03:04Z",
            "2026-1-01T10:03:04Z",
            "2026-12-01T10:3:04Z",
            "2026-12-01T10:03:0aZ",
            "",
        ] {
            assert!(!is_utc_text(refused), "{refused:?}");
        }
        for taken in [
            "2024-02-29T23:59:59Z",
            "2000-02-29T00:00:00Z",
            "1970-01-01T00:00:00Z",
            "9999-12-31T23:59:59Z",
        ] {
            assert!(is_utc_text(taken), "{taken:?}");
        }
    }
}
