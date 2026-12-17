use std::cmp::Ordering;

const WEBKIT_LIBRARIES: [&str; 3] = [
    "libwebkit2gtk-4.1",
    "libjavascriptcoregtk-4.1",
    "libsoup-3.0",
];

const SYSTEM_VERSION_PREFIX: &str = "GLIBC_";
const VERSION_OPENINGS: [&str; 2] = [": version `", ": version '"];
const VERSION_CLOSING: &str = "' not found";
const SYMBOL_LOOKUP_ERROR: &str = "symbol lookup error";
const TRACED_NOT_FOUND: &str = " => not found";
const LOADING_FAILED: &str = "error while loading shared libraries: ";
const CANNOT_OPEN: &str = ": cannot open shared object file";
const SEGMENT_SEPARATOR: &str = ": ";
const PATH_SEPARATOR: char = '/';
const VERSION_SEPARATOR: char = '.';

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum LoaderVerdict {
    WebkitMissing {
        missing: Vec<String>,
    },
    WebkitTooOld {
        detail: String,
    },
    LibraryMissing {
        library: String,
        missing: Vec<String>,
    },
    LibraryTooOld {
        library: String,
        version: String,
    },
    SystemTooOld {
        minimum: String,
    },
    Unknown {
        line: String,
    },
}

impl LoaderVerdict {
    pub fn rule(&self) -> &'static str {
        match self {
            LoaderVerdict::WebkitMissing { .. } => "webkitMissing",
            LoaderVerdict::WebkitTooOld { .. } => "webkitTooOld",
            LoaderVerdict::LibraryMissing { .. } => "libraryMissing",
            LoaderVerdict::LibraryTooOld { .. } => "libraryTooOld",
            LoaderVerdict::SystemTooOld { .. } => "systemTooOld",
            LoaderVerdict::Unknown { .. } => "unknownLoader",
        }
    }
}

struct VersionNeed<'a> {
    line: &'a str,
    library: &'a str,
    version: &'a str,
}

pub fn classify(probe_stderr: &str, trace_stdout: &str) -> LoaderVerdict {
    let lines = || {
        probe_stderr
            .lines()
            .chain(trace_stdout.lines())
            .map(str::trim)
    };
    let needs: Vec<VersionNeed<'_>> = lines().filter_map(version_need).collect();
    if let Some(minimum) = needs
        .iter()
        .filter_map(|need| system_version(need.version))
        .max_by(|left, right| compare_versions(left, right))
    {
        return LoaderVerdict::SystemTooOld {
            minimum: minimum.to_owned(),
        };
    }
    if let Some(need) = needs.iter().find(|need| is_webkit(need.library)) {
        return LoaderVerdict::WebkitTooOld {
            detail: need.line.to_owned(),
        };
    }
    if let Some(need) = needs.first() {
        return LoaderVerdict::LibraryTooOld {
            library: need.library.to_owned(),
            version: need.version.to_owned(),
        };
    }
    if let Some(line) = lines().find(|line| line.contains(SYMBOL_LOOKUP_ERROR)) {
        return LoaderVerdict::WebkitTooOld {
            detail: line.to_owned(),
        };
    }
    let missing = missing_libraries(probe_stderr, trace_stdout);
    if let Some(first) = missing.first() {
        return if missing.iter().any(|name| is_webkit(name)) {
            LoaderVerdict::WebkitMissing { missing }
        } else {
            LoaderVerdict::LibraryMissing {
                library: first.clone(),
                missing,
            }
        };
    }
    LoaderVerdict::Unknown {
        line: probe_stderr
            .lines()
            .map(str::trim)
            .find(|line| !line.is_empty())
            .unwrap_or_default()
            .to_owned(),
    }
}

fn is_webkit(library: &str) -> bool {
    WEBKIT_LIBRARIES
        .iter()
        .any(|prefix| library.starts_with(prefix))
}

fn version_need(line: &str) -> Option<VersionNeed<'_>> {
    let (before, after) = VERSION_OPENINGS
        .iter()
        .find_map(|opening| line.split_once(opening))?;
    let (version, _) = after.split_once(VERSION_CLOSING)?;
    let object = before
        .rsplit(SEGMENT_SEPARATOR)
        .next()
        .unwrap_or(before)
        .trim();
    let library = object.rsplit(PATH_SEPARATOR).next().unwrap_or(object);
    (!library.is_empty() && !version.is_empty()).then_some(VersionNeed {
        line,
        library,
        version,
    })
}

fn system_version(version: &str) -> Option<&str> {
    version
        .strip_prefix(SYSTEM_VERSION_PREFIX)
        .filter(|number| {
            number
                .split(VERSION_SEPARATOR)
                .all(|part| !part.is_empty() && part.bytes().all(|byte| byte.is_ascii_digit()))
        })
}

fn compare_versions(left: &str, right: &str) -> Ordering {
    let parts = |version: &str| -> Vec<u64> {
        version
            .split(VERSION_SEPARATOR)
            .map(|part| part.parse().unwrap_or(u64::MAX))
            .collect()
    };
    parts(left).cmp(&parts(right))
}

fn missing_libraries(probe_stderr: &str, trace_stdout: &str) -> Vec<String> {
    let reported = probe_stderr.lines().filter_map(|line| {
        line.split_once(LOADING_FAILED)
            .and_then(|(_, after)| after.split_once(CANNOT_OPEN))
            .map(|(name, _)| name.trim())
    });
    let traced = trace_stdout
        .lines()
        .filter_map(|line| line.trim().strip_suffix(TRACED_NOT_FOUND))
        .map(str::trim);
    let mut missing: Vec<String> = Vec::new();
    for name in reported.chain(traced) {
        if !name.is_empty() && !missing.iter().any(|known| known == name) {
            missing.push(name.to_owned());
        }
    }
    missing
}

#[cfg(test)]
mod tests {
    use super::*;

    const STOCK_PROBE: &str = "/proc/self/fd/5: error while loading shared libraries: \
                               libgdk-3.so.0: cannot open shared object file: No such file or \
                               directory\n";

    const STOCK_MISSING: [&str; 11] = [
        "libgdk-3.so.0",
        "libgdk_pixbuf-2.0.so.0",
        "libcairo.so.2",
        "libgobject-2.0.so.0",
        "libglib-2.0.so.0",
        "libdbus-1.so.3",
        "libwebkit2gtk-4.1.so.0",
        "libgtk-3.so.0",
        "libsoup-3.0.so.0",
        "libgio-2.0.so.0",
        "libjavascriptcoregtk-4.1.so.0",
    ];

    const OLD_GLIBC_PROBE: &str = "/proc/self/fd/5: /lib/x86_64-linux-gnu/libc.so.6: version \
                                   `GLIBC_2.39' not found (required by /proc/self/fd/5)";

    fn trace(missing: &[&str], found: &[&str]) -> String {
        let mut text = String::from("\tlinux-vdso.so.1 (0x00007ffd5a3f2000)\n");
        for name in missing {
            text.push_str(&format!("\t{name} => not found\n"));
        }
        for name in found {
            text.push_str(&format!(
                "\t{name} => /lib/x86_64-linux-gnu/{name} (0x00007f21a1af0000)\n"
            ));
        }
        text.push_str("\t/lib64/ld-linux-x86-64.so.2 (0x00007f21a1c4f000)\n");
        text
    }

    fn owned(names: &[&str]) -> Vec<String> {
        names.iter().map(|name| (*name).to_owned()).collect()
    }

    #[test]
    fn the_stock_system_lacks_webkit() {
        let verdict = classify(
            STOCK_PROBE,
            &trace(&STOCK_MISSING, &["libgcc_s.so.1", "libm.so.6", "libc.so.6"]),
        );
        assert_eq!(
            verdict,
            LoaderVerdict::WebkitMissing {
                missing: owned(&STOCK_MISSING)
            }
        );
        assert_eq!(verdict.rule(), "webkitMissing");
    }

    #[test]
    fn the_probe_line_alone_names_the_first_missing_library() {
        assert_eq!(
            classify(STOCK_PROBE, ""),
            LoaderVerdict::LibraryMissing {
                library: "libgdk-3.so.0".into(),
                missing: owned(&["libgdk-3.so.0"]),
            }
        );
        assert_eq!(
            classify(
                "/proc/self/fd/5: error while loading shared libraries: libsoup-3.0.so.0: \
                 cannot open shared object file: No such file or directory",
                "",
            ),
            LoaderVerdict::WebkitMissing {
                missing: owned(&["libsoup-3.0.so.0"])
            }
        );
    }

    #[test]
    fn any_missing_webkit_library_is_webkit_missing() {
        for name in [
            "libwebkit2gtk-4.1.so.0",
            "libjavascriptcoregtk-4.1.so.0",
            "libsoup-3.0.so.0",
        ] {
            let verdict = classify("", &trace(&["libnotify.so.4", name], &["libc.so.6"]));
            assert_eq!(
                verdict,
                LoaderVerdict::WebkitMissing {
                    missing: owned(&["libnotify.so.4", name])
                }
            );
        }
    }

    #[test]
    fn another_missing_library_is_named_first() {
        let verdict = classify(
            "/proc/self/fd/5: error while loading shared libraries: libdbus-1.so.3: cannot open \
             shared object file: No such file or directory",
            &trace(&["libayatana.so.1", "libdbus-1.so.3"], &["libc.so.6"]),
        );
        assert_eq!(
            verdict,
            LoaderVerdict::LibraryMissing {
                library: "libdbus-1.so.3".into(),
                missing: owned(&["libdbus-1.so.3", "libayatana.so.1"]),
            }
        );
        assert_eq!(verdict.rule(), "libraryMissing");
        assert_eq!(
            classify("", &trace(&["libwebkit2gtk-4.0.so.37"], &[])),
            LoaderVerdict::LibraryMissing {
                library: "libwebkit2gtk-4.0.so.37".into(),
                missing: owned(&["libwebkit2gtk-4.0.so.37"]),
            }
        );
    }

    #[test]
    fn an_older_glibc_names_the_version_needed() {
        let verdict = classify(OLD_GLIBC_PROBE, "");
        assert_eq!(
            verdict,
            LoaderVerdict::SystemTooOld {
                minimum: "2.39".into()
            }
        );
        assert_eq!(verdict.rule(), "systemTooOld");
        assert_eq!(
            classify("", &format!("\t{OLD_GLIBC_PROBE}\n")),
            LoaderVerdict::SystemTooOld {
                minimum: "2.39".into()
            }
        );
        assert_eq!(
            classify(
                "/proc/self/fd/5: /lib/x86_64-linux-gnu/libc.so.6: version 'GLIBC_2.41' not \
                 found (required by /proc/self/fd/5)",
                "",
            ),
            LoaderVerdict::SystemTooOld {
                minimum: "2.41".into()
            }
        );
    }

    #[test]
    fn the_highest_glibc_needed_wins_over_every_other_reason() {
        let stderr = [
            "/proc/self/fd/5: /lib/x86_64-linux-gnu/libc.so.6: version `GLIBC_2.4' not found \
             (required by /proc/self/fd/5)",
            OLD_GLIBC_PROBE,
            "/proc/self/fd/5: /lib/x86_64-linux-gnu/libm.so.6: version `GLIBC_2.38' not found \
             (required by /proc/self/fd/5)",
            "/proc/self/fd/5: /lib/x86_64-linux-gnu/libdbus-1.so.3: version `LIBDBUS_1_3' not \
             found (required by /proc/self/fd/5)",
            "/proc/self/fd/5: symbol lookup error: /proc/self/fd/5: undefined symbol: x",
        ]
        .join("\n");
        assert_eq!(
            classify(&stderr, &trace(&STOCK_MISSING, &[])),
            LoaderVerdict::SystemTooOld {
                minimum: "2.39".into()
            }
        );
    }

    #[test]
    fn a_version_need_of_another_library_is_library_too_old() {
        let line = "/proc/self/fd/5: /lib/x86_64-linux-gnu/libdbus-1.so.3: version `LIBDBUS_1_3' \
                    not found (required by /proc/self/fd/5)";
        let verdict = classify(line, &trace(&["libgdk-3.so.0"], &[]));
        assert_eq!(
            verdict,
            LoaderVerdict::LibraryTooOld {
                library: "libdbus-1.so.3".into(),
                version: "LIBDBUS_1_3".into(),
            }
        );
        assert_eq!(verdict.rule(), "libraryTooOld");
        assert_eq!(
            classify(
                "/proc/self/fd/5: /lib/x86_64-linux-gnu/libc.so.6: version `GLIBC_PRIVATE' not \
                 found (required by /proc/self/fd/5)",
                "",
            ),
            LoaderVerdict::LibraryTooOld {
                library: "libc.so.6".into(),
                version: "GLIBC_PRIVATE".into(),
            }
        );
        assert_eq!(
            classify("libfoo.so.1: version `FOO_2' not found (required by x)", ""),
            LoaderVerdict::LibraryTooOld {
                library: "libfoo.so.1".into(),
                version: "FOO_2".into(),
            }
        );
    }

    #[test]
    fn a_version_need_of_webkit_is_webkit_too_old() {
        let dbus = "/proc/self/fd/5: /lib/x86_64-linux-gnu/libdbus-1.so.3: version `LIBDBUS_1_3' \
                    not found (required by /proc/self/fd/5)";
        let webkit = "/proc/self/fd/5: /lib/x86_64-linux-gnu/libjavascriptcoregtk-4.1.so.0: \
                      version `JSC_4.1_2.44' not found (required by /proc/self/fd/5)";
        let verdict = classify(&format!("{dbus}\n{webkit}\n"), "");
        assert_eq!(
            verdict,
            LoaderVerdict::WebkitTooOld {
                detail: webkit.into()
            }
        );
        assert_eq!(verdict.rule(), "webkitTooOld");
    }

    #[test]
    fn a_symbol_lookup_error_is_webkit_too_old() {
        let line = "/proc/self/fd/5: symbol lookup error: /proc/self/fd/5: undefined symbol: \
                    webkit_web_view_get_theme_color";
        assert_eq!(
            classify(&format!("{line}\n"), &trace(&[], &["libc.so.6"])),
            LoaderVerdict::WebkitTooOld {
                detail: line.into()
            }
        );
        assert_eq!(
            classify("", &format!("\t{line}\n")),
            LoaderVerdict::WebkitTooOld {
                detail: line.into()
            }
        );
    }

    #[test]
    fn a_symbol_lookup_error_wins_over_missing_libraries() {
        let line = "/proc/self/fd/5: symbol lookup error: /proc/self/fd/5: undefined symbol: \
                    webkit_x";
        assert_eq!(
            classify(line, &trace(&["libfoo.so.1"], &[])),
            LoaderVerdict::WebkitTooOld {
                detail: line.into()
            }
        );
    }

    #[test]
    fn a_version_need_of_another_library_wins_over_a_symbol_lookup_error() {
        let stderr = [
            "/proc/self/fd/5: symbol lookup error: /proc/self/fd/5: undefined symbol: webkit_x",
            "/proc/self/fd/5: /lib/x86_64-linux-gnu/libdbus-1.so.3: version `LIBDBUS_1_3' not \
             found (required by /proc/self/fd/5)",
        ]
        .join("\n");
        assert_eq!(
            classify(&stderr, ""),
            LoaderVerdict::LibraryTooOld {
                library: "libdbus-1.so.3".into(),
                version: "LIBDBUS_1_3".into(),
            }
        );
    }

    #[test]
    fn anything_else_is_unknown_with_the_first_line() {
        let verdict = classify("", "");
        assert_eq!(
            verdict,
            LoaderVerdict::Unknown {
                line: String::new()
            }
        );
        assert_eq!(verdict.rule(), "unknownLoader");
        assert_eq!(
            classify(
                "\n  \nthread 'main' panicked at src/main.rs:3:5:\nboom\n",
                ""
            ),
            LoaderVerdict::Unknown {
                line: "thread 'main' panicked at src/main.rs:3:5:".into()
            }
        );
        assert_eq!(
            classify("Segmentation fault", &trace(&[], &["libc.so.6"])),
            LoaderVerdict::Unknown {
                line: "Segmentation fault".into()
            }
        );
        assert_eq!(
            classify("", "\tstatically linked\n"),
            LoaderVerdict::Unknown {
                line: String::new()
            }
        );
    }

    #[test]
    fn webkit_libraries_are_told_by_their_names() {
        for name in [
            "libwebkit2gtk-4.1.so.0",
            "libjavascriptcoregtk-4.1.so.0",
            "libsoup-3.0.so.0",
        ] {
            assert!(is_webkit(name), "{name}");
        }
        for name in [
            "libwebkit2gtk-4.0.so.37",
            "libsoup-2.4.so.1",
            "libgtk-3.so.0",
            "/usr/lib/libwebkit2gtk-4.1.so.0",
            "",
        ] {
            assert!(!is_webkit(name), "{name}");
        }
    }
}
