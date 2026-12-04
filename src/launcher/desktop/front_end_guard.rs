//! Holds directory embedding to an explicit inventory, without following links into other files.

use std::collections::BTreeSet;
use std::fs::{self, Metadata};
use std::path::Path;

/// The deepest folder `ui/` may hold, counted from `ui/`.
const MAX_UI_DEPTH: usize = 16;
/// The most files `ui/` may hold.
const MAX_UI_FILES: usize = 4096;
/// Every platform configuration Tauri can merge with the enabled JSON format.
const PLATFORM_CONFIGS: [&str; 5] = [
    "tauri.android.conf.json",
    "tauri.ios.conf.json",
    "tauri.linux.conf.json",
    "tauri.macos.conf.json",
    "tauri.windows.conf.json",
];
/// Windows marks junctions and every other reparse point with this attribute.
#[cfg(windows)]
const FILE_ATTRIBUTE_REPARSE_POINT: u32 = 0x400;

/// Checks every file against the list and watches directories so additions rerun the build.
pub(crate) fn check(ui: &Path, list: &Path) -> Result<Vec<String>, String> {
    println!("cargo::rerun-if-changed={}", list.display());
    if !plain_metadata(list)?.is_file() {
        return Err(format!("UI list is not a regular file: {list:?}"));
    }
    let text = fs::read_to_string(list)
        .map_err(|error| format!("UI list cannot be read as UTF-8: {error}"))?;
    let listed = read_list(&text)?;
    let mut found = Vec::new();
    walk(ui, "", 0, &mut found)?;
    found.sort();
    let listed_set: BTreeSet<_> = listed.iter().collect();
    let found_set: BTreeSet<_> = found.iter().collect();
    if let Some(path) = found_set.difference(&listed_set).next() {
        return Err(format!("UI file is not listed: {path:?}"));
    }
    if let Some(path) = listed_set.difference(&found_set).next() {
        return Err(format!("Listed UI file is missing: {path:?}"));
    }
    Ok(listed)
}

/// Refuses overrides that could bypass the checked directory, even when the key is escaped.
pub(crate) fn check_override(config: Option<&str>) -> Result<(), String> {
    let Some(config) = config else {
        return Ok(());
    };
    check_named_override(config, "TAURI_CONFIG")
}

/// Holds platform patches to the same embedding rule as the environment patch.
pub(crate) fn check_platform_overrides(manifest: &Path) -> Result<(), String> {
    platform_overrides(manifest, |path| {
        println!("cargo::rerun-if-changed={}", path.display());
    })
}

fn platform_overrides(manifest: &Path, mut watch: impl FnMut(&Path)) -> Result<(), String> {
    // Absent patches must be watched too, so adding one cannot reuse an unchecked build.
    for name in PLATFORM_CONFIGS {
        watch(&manifest.join(name));
    }
    for name in PLATFORM_CONFIGS {
        let path = manifest.join(name);
        let metadata = match fs::symlink_metadata(&path) {
            Ok(metadata) => metadata,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => continue,
            Err(error) => {
                return Err(format!(
                    "Tauri configuration cannot be inspected: {path:?}: {error}"
                ));
            }
        };
        if is_link(&metadata) || !metadata.is_file() {
            return Err(format!(
                "Tauri configuration is not a regular file: {path:?}"
            ));
        }
        let config = fs::read_to_string(&path).map_err(|error| {
            format!("Tauri configuration cannot be read as UTF-8: {path:?}: {error}")
        })?;
        check_named_override(&config, name)?;
    }
    Ok(())
}

fn check_named_override(config: &str, name: &str) -> Result<(), String> {
    let parsed: serde_json::Value =
        serde_json::from_str(config).map_err(|error| format!("{name} is not JSON: {error}"))?;
    let object = parsed
        .as_object()
        .ok_or_else(|| format!("{name} must be a JSON object"))?;
    if object.contains_key("build") {
        return Err(format!("{name} must not override build"));
    }
    Ok(())
}

/// Reads portable spellings before any path API can normalize their components.
fn read_list(text: &str) -> Result<Vec<String>, String> {
    let mut paths = Vec::new();
    let mut lowercase = BTreeSet::new();
    let mut uppercase = BTreeSet::new();
    for path in text.lines() {
        check_path(path)?;
        if !lowercase.insert(path.to_lowercase()) || !uppercase.insert(path.to_uppercase()) {
            return Err(format!(
                "UI list repeats a path ignoring letter case: {path:?}"
            ));
        }
        if paths
            .last()
            .is_some_and(|previous: &String| previous.as_str() >= path)
        {
            return Err("UI list is not in byte order".to_owned());
        }
        if paths.len() == MAX_UI_FILES {
            return Err(format!("UI list exceeds {MAX_UI_FILES} files"));
        }
        paths.push(path.to_owned());
    }
    Ok(paths)
}

fn check_path(path: &str) -> Result<(), String> {
    if path.contains(['\\', ':'])
        || path.chars().any(char::is_control)
        || path
            .split('/')
            .any(|part| part.is_empty() || matches!(part, "." | "..") || part.ends_with(['.', ' ']))
    {
        return Err(format!("UI path is not a plain relative path: {path:?}"));
    }
    Ok(())
}

/// Checks metadata without following a symlink or a Windows reparse point.
fn plain_metadata(path: &Path) -> Result<Metadata, String> {
    let metadata = fs::symlink_metadata(path)
        .map_err(|error| format!("UI entry cannot be inspected: {path:?}: {error}"))?;
    if is_link(&metadata) {
        return Err(format!("UI entry is a link or reparse point: {path:?}"));
    }
    Ok(metadata)
}

fn is_link(metadata: &Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        metadata.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT != 0
    }
    #[cfg(not(windows))]
    {
        metadata.file_type().is_symlink()
    }
}

fn walk(
    folder: &Path,
    relative: &str,
    depth: usize,
    found: &mut Vec<String>,
) -> Result<(), String> {
    if !plain_metadata(folder)?.is_dir() {
        return Err(format!("UI entry is not a folder: {folder:?}"));
    }
    if depth > MAX_UI_DEPTH {
        return Err(format!(
            "UI exceeds {MAX_UI_DEPTH} folders deep: {relative:?}"
        ));
    }
    println!("cargo::rerun-if-changed={}", folder.display());
    for entry in fs::read_dir(folder)
        .map_err(|error| format!("UI folder cannot be read: {folder:?}: {error}"))?
    {
        let entry = entry.map_err(|error| format!("UI entry cannot be read: {error}"))?;
        let name = entry
            .file_name()
            .into_string()
            .map_err(|name| format!("UI name is not UTF-8: {name:?}"))?;
        let relative = if relative.is_empty() {
            name
        } else {
            format!("{relative}/{name}")
        };
        check_path(&relative)?;
        let path = entry.path();
        let metadata = plain_metadata(&path)?;
        if metadata.is_dir() {
            walk(&path, &relative, depth + 1, found)?;
        } else if metadata.is_file() {
            if found.len() == MAX_UI_FILES {
                return Err(format!("UI exceeds {MAX_UI_FILES} files"));
            }
            found.push(relative);
        } else {
            return Err(format!("UI entry is neither a file nor a folder: {path:?}"));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn fixture() -> (tempfile::TempDir, PathBuf, PathBuf) {
        let temp = tempfile::tempdir().unwrap();
        let ui = temp.path().join("ui");
        let list = temp.path().join("ui-files.txt");
        fs::create_dir(&ui).unwrap();
        fs::write(ui.join("index.html"), "page").unwrap();
        fs::write(&list, "index.html\n").unwrap();
        (temp, ui, list)
    }

    #[test]
    fn an_unlisted_file_is_refused() {
        let (_temp, ui, list) = fixture();
        fs::create_dir(ui.join("nested")).unwrap();
        fs::write(ui.join("nested/extra.js"), "extra").unwrap();
        let error = check(&ui, &list).unwrap_err();
        assert!(error.contains("not listed"), "{error}");
        assert!(error.contains("nested/extra.js"), "{error}");
    }

    #[test]
    fn a_missing_file_is_refused() {
        let (_temp, ui, list) = fixture();
        fs::write(&list, "absent.js\nindex.html\n").unwrap();
        let error = check(&ui, &list).unwrap_err();
        assert!(error.contains("missing"), "{error}");
        assert!(error.contains("absent.js"), "{error}");
    }

    #[test]
    fn nested_files_keep_their_names_in_byte_order() {
        let (_temp, ui, list) = fixture();
        fs::create_dir(ui.join("empty")).unwrap();
        for directory in ["a", "ä"] {
            fs::create_dir(ui.join(directory)).unwrap();
            fs::write(ui.join(directory).join("data.json"), "{}").unwrap();
        }
        let expected = ["a/data.json", "index.html", "ä/data.json"];
        fs::write(&list, expected.join("\r\n") + "\r\n").unwrap();
        assert_eq!(check(&ui, &list).unwrap(), expected);
    }

    #[test]
    fn a_case_twin_in_the_list_is_refused() {
        for text in [
            "index.html\nindex.html\n",
            "INDEX.html\nindex.html\n",
            "Ä.js\nä.js\n",
            "Σ.js\nς.js\n",
            "SS.js\nß.js\n",
        ] {
            let error = read_list(text).unwrap_err();
            assert!(error.contains("letter case"), "{error}");
        }
    }

    #[test]
    fn list_entries_are_plain_relative_paths_in_byte_order() {
        for path in [
            "",
            "/index.html",
            "//host/file",
            "C:/index.html",
            "C:index.html",
            "a\\b.js",
            ".",
            "..",
            "./index.html",
            "../index.html",
            "a/./b",
            "a/../b",
            "a//b",
            "a/",
            "a\0b",
            "a\tb",
            "a\rb",
            "a. /b",
            "a./b",
            "a /b",
        ] {
            assert!(read_list(&format!("{path}\n")).is_err(), "{path:?}");
        }
        assert!(read_list("index.html\n\n").is_err());
        let error = read_list("z.js\na.js\n").unwrap_err();
        assert!(error.contains("byte order"), "{error}");
    }

    #[test]
    fn a_tauri_config_with_build_is_refused() {
        for config in [
            r#"{"build":{"frontendDist":"elsewhere"}}"#,
            r#"{"build":{"devUrl":"http://localhost"}}"#,
            r#"{"build":{}}"#,
            r#"{"build":null}"#,
            r#"{"build":false}"#,
            r#"{"b\u0075ild":{"frontendDist":"elsewhere"}}"#,
            r#"{"build":{},"build":null}"#,
        ] {
            let error = check_override(Some(config)).unwrap_err();
            assert!(
                error.contains("must not override build"),
                "{config}: {error}"
            );
        }
        assert!(check_override(None).is_ok());
        for config in [
            "{}",
            r#"{"version":"1.0.0-beta.1"}"#,
            r#"{"productName":"build"}"#,
        ] {
            assert!(check_override(Some(config)).is_ok(), "{config}");
        }
        for config in ["", "{", "null", "[]", r#"{"build":{},}"#] {
            assert!(check_override(Some(config)).is_err(), "{config}");
        }
    }

    #[test]
    fn platform_patches_cannot_select_a_tree_with_the_same_file_names() {
        let (temp, ui, list) = fixture();
        let manifest = temp.path().join("desktop");
        let alternate = temp.path().join("elsewhere");
        fs::create_dir(&manifest).unwrap();
        fs::create_dir(&alternate).unwrap();
        fs::write(alternate.join("index.html"), "different page").unwrap();
        assert_eq!(
            check(&ui, &list).unwrap(),
            check(&alternate, &list).unwrap()
        );
        assert_ne!(
            fs::read(ui.join("index.html")).unwrap(),
            fs::read(alternate.join("index.html")).unwrap()
        );
        for name in PLATFORM_CONFIGS {
            let patch = manifest.join(name);
            fs::write(&patch, r#"{"build":{"frontendDist":"../elsewhere"}}"#).unwrap();
            let error = check_platform_overrides(&manifest).unwrap_err();
            assert!(error.contains(name), "{error}");
            assert!(error.contains("must not override build"), "{error}");
            fs::remove_file(patch).unwrap();
        }
    }

    #[test]
    fn absent_platform_patches_are_watched() {
        let temp = tempfile::tempdir().unwrap();
        let mut watched = Vec::new();
        platform_overrides(temp.path(), |path| watched.push(path.to_owned())).unwrap();
        let expected = [
            "tauri.android.conf.json",
            "tauri.ios.conf.json",
            "tauri.linux.conf.json",
            "tauri.macos.conf.json",
            "tauri.windows.conf.json",
        ]
        .map(|name| temp.path().join(name));
        assert_eq!(watched, expected);
        fs::write(
            temp.path().join("tauri.linux.conf.json"),
            r#"{"build":null}"#,
        )
        .unwrap();
        watched.clear();
        assert!(platform_overrides(temp.path(), |path| watched.push(path.to_owned())).is_err());
        assert_eq!(watched, expected);
    }

    #[test]
    fn platform_patches_must_be_json_objects_without_build() {
        let temp = tempfile::tempdir().unwrap();
        let patch = temp.path().join("tauri.linux.conf.json");
        for config in [
            r#"{"b\u0075ild":{"frontendDist":"../elsewhere"}}"#,
            r#"{"build":{"devUrl":"http://localhost"}}"#,
            r#"{"build":{}}"#,
            r#"{"build":null}"#,
            r#"{"build":false}"#,
            r#"{"build":{},"build":null}"#,
            "",
            "{",
            "null",
            "[]",
        ] {
            fs::write(&patch, config).unwrap();
            let error = check_platform_overrides(temp.path()).unwrap_err();
            assert!(error.contains("tauri.linux.conf.json"), "{error}");
        }
        for config in ["{}", r#"{"productName":"build"}"#] {
            fs::write(&patch, config).unwrap();
            assert!(check_platform_overrides(temp.path()).is_ok(), "{config}");
        }
        fs::write(&patch, [0xff]).unwrap();
        assert!(
            check_platform_overrides(temp.path())
                .unwrap_err()
                .contains("UTF-8")
        );
        fs::remove_file(&patch).unwrap();
        fs::create_dir(&patch).unwrap();
        assert!(
            check_platform_overrides(temp.path())
                .unwrap_err()
                .contains("not a regular file")
        );
    }

    #[test]
    fn too_deep_and_too_many_are_refused() {
        let (_temp, ui, list) = fixture();
        let mut deepest = ui.clone();
        let relative = vec!["d"; MAX_UI_DEPTH].join("/");
        for _ in 0..MAX_UI_DEPTH {
            deepest.push("d");
            fs::create_dir(&deepest).unwrap();
        }
        fs::write(deepest.join("page.js"), "").unwrap();
        fs::write(&list, format!("{relative}/page.js\nindex.html\n")).unwrap();
        assert!(check(&ui, &list).is_ok());
        fs::create_dir(deepest.join("too-deep")).unwrap();
        let error = check(&ui, &list).unwrap_err();
        assert!(error.contains("folders deep"), "{error}");

        let (_temp, ui, list) = fixture();
        let mut names = vec!["index.html".to_owned()];
        for number in 1..MAX_UI_FILES {
            let name = format!("file-{number:04}.js");
            fs::write(ui.join(&name), "").unwrap();
            names.push(name);
        }
        names.sort();
        fs::write(&list, names.join("\n") + "\n").unwrap();
        assert_eq!(check(&ui, &list).unwrap().len(), MAX_UI_FILES);
        fs::write(ui.join("one-too-many.js"), "").unwrap();
        let error = check(&ui, &list).unwrap_err();
        assert!(
            error.contains(&format!("exceeds {MAX_UI_FILES} files")),
            "{error}"
        );
        names.push("one-too-many.js".to_owned());
        let error = read_list(&names.join("\n")).unwrap_err();
        assert!(
            error.contains(&format!("exceeds {MAX_UI_FILES} files")),
            "{error}"
        );
    }

    #[test]
    fn invalid_roots_and_lists_are_refused() {
        let (_temp, ui, list) = fixture();
        assert!(check(&ui.join("absent"), &list).is_err());
        assert!(check(&ui.join("index.html"), &list).is_err());
        assert!(check(&ui, &list.with_extension("absent")).is_err());
        assert!(check(&ui, &ui).is_err());
        fs::write(&list, [0xff]).unwrap();
        let error = check(&ui, &list).unwrap_err();
        assert!(error.contains("UTF-8"), "{error}");
    }

    /// Windows may withhold symlink creation; all other errors still fail the fixture.
    fn directory_link(target: &Path, link: &Path) -> bool {
        #[cfg(unix)]
        let result = std::os::unix::fs::symlink(target, link);
        #[cfg(windows)]
        let result = std::os::windows::fs::symlink_dir(target, link);
        #[cfg(windows)]
        if result
            .as_ref()
            .is_err_and(|error| error.raw_os_error() == Some(1314))
        {
            eprintln!("skipped directory symlink: Windows did not grant symlink creation");
            return false;
        }
        result.unwrap();
        true
    }

    #[test]
    fn a_link_is_refused() {
        let (temp, ui, list) = fixture();
        let outside = temp.path().join("outside");
        fs::create_dir(&outside).unwrap();
        fs::write(outside.join("kept.txt"), "untouched").unwrap();
        let root_link = temp.path().join("root-link");
        if !directory_link(&outside, &root_link) {
            return;
        }
        for (root, inventory) in [(&root_link, &list), (&ui, &root_link)] {
            let error = check(root, inventory).unwrap_err();
            assert!(error.contains("link or reparse point"), "{error}");
        }
        assert!(directory_link(&outside, &ui.join("nested-link")));
        let error = check(&ui, &list).unwrap_err();
        assert!(error.contains("link or reparse point"), "{error}");
        assert_eq!(
            fs::read_to_string(outside.join("kept.txt")).unwrap(),
            "untouched"
        );
    }

    #[test]
    fn a_linked_platform_patch_is_refused() {
        let temp = tempfile::tempdir().unwrap();
        let outside = temp.path().join("outside");
        let manifest = temp.path().join("desktop");
        fs::create_dir(&outside).unwrap();
        fs::create_dir(&manifest).unwrap();
        fs::write(outside.join("kept.txt"), "untouched").unwrap();
        if !directory_link(&outside, &manifest.join("tauri.windows.conf.json")) {
            return;
        }
        assert!(
            check_platform_overrides(&manifest)
                .unwrap_err()
                .contains("not a regular file")
        );
        assert_eq!(
            fs::read_to_string(outside.join("kept.txt")).unwrap(),
            "untouched"
        );
    }

    #[cfg(unix)]
    #[test]
    fn file_and_dangling_platform_patch_links_are_refused() {
        let temp = tempfile::tempdir().unwrap();
        let outside = temp.path().join("outside.json");
        let manifest = temp.path().join("desktop");
        fs::create_dir(&manifest).unwrap();
        fs::write(&outside, "{}").unwrap();
        std::os::unix::fs::symlink(&outside, manifest.join("tauri.linux.conf.json")).unwrap();
        assert!(
            check_platform_overrides(&manifest)
                .unwrap_err()
                .contains("not a regular file")
        );
        fs::remove_file(outside).unwrap();
        assert!(
            check_platform_overrides(&manifest)
                .unwrap_err()
                .contains("not a regular file")
        );
    }

    #[cfg(unix)]
    #[test]
    fn file_and_dangling_links_are_refused() {
        let (temp, ui, list) = fixture();
        let outside = temp.path().join("outside.txt");
        fs::write(&outside, "untouched").unwrap();
        let list_link = temp.path().join("list-link");
        std::os::unix::fs::symlink(&list, &list_link).unwrap();
        assert!(
            check(&ui, &list_link)
                .unwrap_err()
                .contains("link or reparse point")
        );
        let link = ui.join("linked.txt");
        std::os::unix::fs::symlink(&outside, &link).unwrap();
        assert!(
            check(&ui, &list)
                .unwrap_err()
                .contains("link or reparse point")
        );
        fs::remove_file(&outside).unwrap();
        assert!(
            check(&ui, &list)
                .unwrap_err()
                .contains("link or reparse point")
        );
    }

    #[test]
    fn non_utf8_names_are_refused() {
        #[cfg(unix)]
        let name = {
            use std::os::unix::ffi::OsStringExt;
            std::ffi::OsString::from_vec(vec![0xff])
        };
        #[cfg(windows)]
        let name = {
            use std::os::windows::ffi::OsStringExt;
            std::ffi::OsString::from_wide(&[0xd800])
        };
        let (_temp, ui, list) = fixture();
        fs::write(ui.join(name), "").unwrap();
        let error = check(&ui, &list).unwrap_err();
        assert!(error.contains("not UTF-8"), "{error}");
    }

    #[cfg(unix)]
    #[test]
    fn special_files_are_refused() {
        let (_temp, ui, list) = fixture();
        let _socket = std::os::unix::net::UnixListener::bind(ui.join("socket")).unwrap();
        let error = check(&ui, &list).unwrap_err();
        assert!(error.contains("neither a file nor a folder"), "{error}");
    }

    #[test]
    fn the_embedded_files_are_the_listed_ones() {
        let manifest = Path::new(env!("CARGO_MANIFEST_DIR"));
        let listed = check(&manifest.join("../ui"), &manifest.join("ui-files.txt")).unwrap();
        let context = crate::context::<tauri::Wry>();
        let mut embedded: Vec<_> = context
            .assets()
            .iter()
            .map(|(key, _)| {
                key.strip_prefix('/')
                    .expect("asset paths start at the root")
                    .to_owned()
            })
            .collect();
        embedded.sort();
        assert_eq!(embedded, listed);
    }
}
