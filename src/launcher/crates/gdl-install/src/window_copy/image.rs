use std::ffi::OsStr;
use std::path::Path;

use super::{BUNDLE_FOLDER, COPY_FOLDER, MEMFD_NAME, is_copy_name};
use crate::LAUNCHER_IDENTIFIER;
use crate::folder::STATE_DIR;
use crate::handover::same_path;

const MEMFD_IMAGE_PREFIX: &str = "/memfd:";
const BUNDLE_PROGRAM: [&str; 3] = ["usr", "bin", "gdl-launcher"];

pub(crate) fn is_window_image(image: &Path, root: &Path) -> bool {
    let memfd = image
        .to_str()
        .and_then(|text| text.strip_prefix(MEMFD_IMAGE_PREFIX));
    memfd == Some(MEMFD_NAME) || is_window_copy(image, root) || is_bundle_window(image, root)
}

fn is_window_copy(image: &Path, root: &Path) -> bool {
    let (Some(folder), Some(name)) = (image.parent(), image.file_name().and_then(OsStr::to_str))
    else {
        return false;
    };
    let identifier = Some(OsStr::new(LAUNCHER_IDENTIFIER));
    is_copy_name(name)
        && (same_path(folder, &root.join(STATE_DIR).join(COPY_FOLDER))
            || folder.file_name() == identifier
            || (folder.file_name() == Some(OsStr::new(COPY_FOLDER))
                && folder.parent().and_then(Path::file_name) == identifier))
}

fn is_bundle_window(image: &Path, root: &Path) -> bool {
    let mut bundle = image;
    for name in BUNDLE_PROGRAM.iter().rev() {
        if bundle.file_name() != Some(OsStr::new(name)) {
            return false;
        }
        let Some(parent) = bundle.parent() else {
            return false;
        };
        bundle = parent;
    }
    let (Some(window), Some(name)) = (bundle.parent(), bundle.file_name().and_then(OsStr::to_str))
    else {
        return false;
    };
    if !is_copy_name(name) || window.file_name() != Some(OsStr::new(BUNDLE_FOLDER)) {
        return false;
    }
    let Some(above) = window.parent() else {
        return false;
    };
    let identifier = Some(OsStr::new(LAUNCHER_IDENTIFIER));
    same_path(above, &root.join(STATE_DIR).join(COPY_FOLDER))
        || above.file_name() == identifier
        || (above.file_name() == Some(OsStr::new(COPY_FOLDER))
            && above.parent().and_then(Path::file_name) == identifier)
}

#[cfg(test)]
mod tests {
    use std::path::{Path, PathBuf};

    use super::is_window_image;

    const DIGEST: &str = "6676c98bda08bb7834d6f74640dcc2335e66811a2a5a2c0a91dbfe0237d0802f";
    const IDENTIFIER: &str = "io.github.sabishii-bit.gdl-launcher";

    fn program(folder: PathBuf) -> PathBuf {
        folder.join(DIGEST).join("usr/bin/gdl-launcher")
    }

    #[test]
    fn every_beta_image_and_every_bundle_image_is_the_window() {
        let root = Path::new("/home/deck/Games/Gauntlet");
        let cache = Path::new("/home/deck/.cache").join(IDENTIFIER);
        let runtime = Path::new("/run/user/1000").join(IDENTIFIER);
        for image in [
            PathBuf::from("/memfd:gdl-launcher"),
            root.join(".gdl-launcher/bin").join(DIGEST),
            cache.join("bin").join(DIGEST),
            runtime.join(DIGEST),
            program(root.join(".gdl-launcher/bin/window")),
            program(cache.join("bin/window")),
            program(runtime.join("window")),
        ] {
            assert!(is_window_image(&image, root), "{}", image.display());
        }
    }

    #[test]
    fn lookalikes_outside_a_state_or_identifier_folder_are_not() {
        let root = Path::new("/home/deck/Games/Gauntlet");
        for image in [
            program(PathBuf::from("/tmp/window")),
            program(PathBuf::from("/home/deck/.cache/other/bin/window")),
            program(root.join("bin/window")),
            root.join(".gdl-launcher/bin/window").join(DIGEST),
            Path::new("/home/deck/.cache")
                .join(IDENTIFIER)
                .join("bin/window")
                .join("not-a-digest/usr/bin/gdl-launcher"),
            Path::new("/home/deck/.cache")
                .join(IDENTIFIER)
                .join("bin/window")
                .join(DIGEST)
                .join("usr/bin/gauntlet"),
            PathBuf::from("/memfd:other"),
        ] {
            assert!(!is_window_image(&image, root), "{}", image.display());
        }
    }
}
