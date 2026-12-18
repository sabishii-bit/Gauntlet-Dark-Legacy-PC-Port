mod chain;
mod manifest;
mod pruning;
#[cfg(test)]
mod tests;
mod tree;
mod unpacking;

use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom};
use std::path::Path;
use std::time::Instant;

use gdl_files::BLOCK_LEN;
use gdl_media::Sha256Digest;
use sha2::{Digest, Sha256};

use super::{CopyError, CopyEvent, CopyPlace, PlacedWindow};
use crate::sections::Sections;

pub use manifest::{
    BUNDLE_VARIABLES, BundleFile, BundleManifest, BundleVariable, MANIFEST_SCHEMA, ManifestError,
    is_bundle_path,
};

pub use crate::WINDOW_BUNDLE_SECTION;

pub const BUNDLE_MANIFEST: &str = "gdl-window.json";
pub const BUNDLE_FOLDER: &str = "window";
pub const MAX_BUNDLE_FILES: usize = 4096;
pub const MAX_BUNDLE_FILE_LEN: u64 = 512 << 20;
pub const MAX_BUNDLE_LEN: u64 = 1 << 30;
pub const MAX_MANIFEST_LEN: u64 = 4 << 20;
pub const MAX_BUNDLE_DEPTH: usize = 12;
pub const MAX_COMPONENT_LEN: usize = 255;
pub const SPACE_MARGIN: u64 = 16 << 20;

pub fn place_bundle(
    launcher: &mut Sections<File>,
    places: &[CopyPlace],
    euid: u32,
    events: &mut dyn FnMut(CopyEvent),
) -> Result<PlacedWindow, CopyError> {
    let begun = Instant::now();
    let source = unpacking::BundleSource::of(launcher)?;
    let placed = chain::BundlePlaceChain::new(places, euid).place(launcher, &source, events)?;
    Ok(PlacedWindow {
        copy: placed.program,
        placement: placed.placement,
        place: Some(placed.index),
        elapsed: begun.elapsed(),
        hold: Some(placed.hold),
    })
}

fn file_digest(mut file: &File) -> io::Result<Sha256Digest> {
    file.seek(SeekFrom::Start(0))?;
    let mut block = vec![0; BLOCK_LEN];
    let mut hasher = Sha256::new();
    loop {
        match file.read(&mut block) {
            Ok(0) => return Ok(Sha256Digest(hasher.finalize().into())),
            Ok(read) => hasher.update(&block[..read]),
            Err(error) if error.kind() == io::ErrorKind::Interrupted => {}
            Err(error) => return Err(error),
        }
    }
}

pub fn bundle_damaged(bundle: &Path) -> io::Result<bool> {
    let manifest = BundleManifest::read(bundle).map_err(io::Error::other)?;
    let root = File::open(bundle)?;
    let mut tree = tree::BundleTree::reading(&root);
    for file in &manifest.files {
        let opened = match tree.open(&file.path) {
            Ok(opened) => opened,
            Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(true),
            Err(error) => return Err(error),
        };
        if file_digest(&opened)? != file.sha256 {
            return Ok(true);
        }
    }
    Ok(false)
}

pub fn discard_bundle(bundle: &Path) -> io::Result<bool> {
    let (Some(parent), Some(name)) = (bundle.parent(), bundle.file_name()) else {
        return Ok(false);
    };
    let folder = File::open(parent)?;
    Ok(matches!(
        chain::discard(&folder, name)?,
        chain::Discard::Removed
    ))
}
