#![allow(unsafe_code)]

use std::ffi::OsString;
use std::fs::File;
use std::io;
use std::path::{Path, PathBuf};

use gdl_install::window_copy::{BUNDLE_MANIFEST, BundleManifest};
use gdl_session::bundle_environment::BundleEnvironmentBuilder;

use super::web_engine::{OWN_THREADS, set_when_alone, threads};
use crate::host::AppliedBundle;

const PROGRAM_DEPTH: usize = 3;

pub(crate) fn bundle_of(program: &Path) -> Option<(PathBuf, BundleManifest)> {
    let root = program.ancestors().nth(PROGRAM_DEPTH)?.to_path_buf();
    let manifest = BundleManifest::read(&root).ok()?;
    let relative = program.strip_prefix(&root).ok()?;
    (relative == Path::new(&manifest.program)).then_some((root, manifest))
}

pub(crate) fn changes(
    root: &Path,
    manifest: &BundleManifest,
    host: &[(OsString, OsString)],
) -> Vec<(OsString, Option<OsString>)> {
    let variables: Vec<(String, String)> = manifest
        .environment
        .iter()
        .map(|variable| (variable.name.clone(), variable.path.clone()))
        .collect();
    let built = BundleEnvironmentBuilder::new(root)
        .variables(&variables)
        .data_folder(&manifest.data_folder)
        .host(host)
        .build();
    built
        .removals
        .into_iter()
        .map(|name| (name, None))
        .chain(
            built
                .sets
                .into_iter()
                .map(|(name, value)| (name, Some(value))),
        )
        .collect()
}

pub(crate) fn apply_bundled_libraries(
    host: &[(OsString, OsString)],
) -> io::Result<Option<AppliedBundle>> {
    let Ok(program) = std::env::current_exe() else {
        return Ok(None);
    };
    let Some((root, manifest)) = bundle_of(&program) else {
        return Ok(None);
    };
    let hold = File::open(root.join(BUNDLE_MANIFEST))?;
    hold.lock_shared()?;
    set_when_alone(
        &changes(&root, &manifest, host),
        || threads(Path::new(OWN_THREADS)),
        |name, value| unsafe {
            match value {
                Some(value) => std::env::set_var(name, value),
                None => std::env::remove_var(name),
            }
        },
    )?;
    std::env::set_current_dir(root.join(&manifest.working_folder))?;
    Ok(Some(AppliedBundle { _hold: hold }))
}

#[cfg(test)]
mod tests {
    use std::fs;

    use gdl_fixtures::{BUNDLE_PROGRAM_PATH, WindowBundleBuilder};

    use super::*;

    fn unpacked(builder: &WindowBundleBuilder) -> tempfile::TempDir {
        let dir = tempfile::tempdir().unwrap();
        fs::write(dir.path().join(BUNDLE_MANIFEST), builder.manifest_bytes()).unwrap();
        dir
    }

    #[test]
    fn only_the_manifests_own_program_is_bundled() {
        let builder = WindowBundleBuilder::new(b"program");
        let dir = unpacked(&builder);
        let program = dir.path().join(BUNDLE_PROGRAM_PATH);
        let (root, manifest) = bundle_of(&program).unwrap();
        assert_eq!(root, dir.path());
        assert_eq!(manifest.program, BUNDLE_PROGRAM_PATH);
        assert!(bundle_of(&dir.path().join("usr/bin/other")).is_none());
        assert!(bundle_of(&dir.path().join("usr/lib/gdl-launcher")).is_none());
        let plain = tempfile::tempdir().unwrap();
        assert!(bundle_of(&plain.path().join(BUNDLE_PROGRAM_PATH)).is_none());
        assert!(bundle_of(Path::new("/gdl-launcher")).is_none());
    }

    #[test]
    fn removals_come_before_the_bundles_settings() {
        let builder = WindowBundleBuilder::new(b"program");
        let dir = unpacked(&builder);
        let (root, manifest) = bundle_of(&dir.path().join(BUNDLE_PROGRAM_PATH)).unwrap();
        let host = [(OsString::from("HOME"), OsString::from("/home/deck"))];
        let made = changes(&root, &manifest, &host);
        let removed: Vec<&OsString> = made
            .iter()
            .take_while(|(_, value)| value.is_none())
            .map(|(name, _)| name)
            .collect();
        assert_eq!(
            removed,
            [
                "GDL_HOST_LD_LIBRARY_PATH",
                "GIO_EXTRA_MODULES",
                "GTK_MODULES",
                "GTK3_MODULES",
                "WEBKIT_FORCE_SANDBOX"
            ]
        );
        assert!(made.contains(&(
            OsString::from("GSETTINGS_SCHEMA_DIR"),
            Some(root.join("usr/share/glib-2.0/schemas").into_os_string())
        )));
        assert!(made.contains(&(
            OsString::from("GTK_DATA_PREFIX"),
            Some(root.clone().into_os_string())
        )));
    }
}
