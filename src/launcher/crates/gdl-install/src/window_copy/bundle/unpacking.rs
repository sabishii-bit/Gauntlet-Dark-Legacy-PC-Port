use std::collections::BTreeSet;
use std::ffi::OsString;
use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom, Write};

use gdl_files::BLOCK_LEN;
use gdl_media::Sha256Digest;
use sha2::{Digest, Sha256};
use zip::ZipArchive;

use super::manifest::{BundleFile, BundleManifest};
use super::tree::BundleTree;
use super::{BUNDLE_MANIFEST, MAX_MANIFEST_LEN, WINDOW_BUNDLE_SECTION};
use crate::sections::{SectionView, Sections};
use crate::window_copy::CopyError;

pub(super) const PROGRAM_MODE: u32 = 0o700;
pub(super) const FILE_MODE: u32 = 0o600;
const END_RECORD: [u8; 4] = [0x50, 0x4b, 0x05, 0x06];
const END_RECORD_LEN: usize = 22;
const END_RECORD_ENTRIES_AT: usize = 10;

pub(super) struct BundleSource {
    pub(super) size: u64,
    pub(super) sha256: Sha256Digest,
    pub(super) name: OsString,
}

impl BundleSource {
    pub(super) fn of(launcher: &Sections<File>) -> Result<BundleSource, CopyError> {
        let section = launcher
            .sections()
            .iter()
            .find(|section| section.name == WINDOW_BUNDLE_SECTION)
            .ok_or(CopyError::NoWindowSection)?;
        Ok(BundleSource {
            size: section.size,
            sha256: section.sha256,
            name: OsString::from(section.sha256.hex()),
        })
    }

    pub(super) fn hex(&self) -> &str {
        self.name.to_str().unwrap_or_default()
    }
}

pub(super) enum UnpackFailure {
    Read(io::Error),
    Write(io::Error),
    Damaged(Sha256Digest),
    Refused(String),
}

impl UnpackFailure {
    pub(super) fn into_copy_error(self, source: &BundleSource) -> Result<io::Error, CopyError> {
        match self {
            UnpackFailure::Write(error) => Ok(error),
            UnpackFailure::Read(error) => Err(CopyError::LauncherUnreadable(error)),
            UnpackFailure::Damaged(found) => Err(CopyError::WindowDamaged {
                expected: source.sha256,
                found,
            }),
            UnpackFailure::Refused(detail) => Err(CopyError::BundleRefused { detail }),
        }
    }
}

fn read_failure(error: impl std::fmt::Display) -> UnpackFailure {
    UnpackFailure::Read(io::Error::other(error.to_string()))
}

pub(super) struct BundleUnpacking<'a> {
    archive: ZipArchive<SectionView<'a, File>>,
    manifest: BundleManifest,
    manifest_bytes: Vec<u8>,
}

impl<'a> BundleUnpacking<'a> {
    pub(super) fn open(
        launcher: &'a mut Sections<File>,
        source: &BundleSource,
    ) -> Result<BundleUnpacking<'a>, UnpackFailure> {
        let found = section_digest(launcher, source.size)?;
        if found != source.sha256 {
            return Err(UnpackFailure::Damaged(found));
        }
        let mut view = launcher
            .section(WINDOW_BUNDLE_SECTION)
            .map_err(read_failure)?;
        let declared = declared_entries(&mut view)?;
        let mut archive = ZipArchive::new(view)
            .map_err(|error| UnpackFailure::Refused(format!("not a zip: {error}")))?;
        if declared != archive.len() {
            return Err(UnpackFailure::Refused(format!(
                "the zip declares {declared} entries and holds {} by name",
                archive.len()
            )));
        }
        let manifest_bytes = read_manifest(&mut archive)?;
        let manifest = BundleManifest::parse(&manifest_bytes)
            .map_err(|error| UnpackFailure::Refused(error.to_string()))?;
        check_entries(&mut archive, &manifest)?;
        Ok(BundleUnpacking {
            archive,
            manifest,
            manifest_bytes,
        })
    }

    pub(super) fn manifest(&self) -> &BundleManifest {
        &self.manifest
    }

    pub(super) fn unpack_into(&mut self, root: &File) -> Result<(), UnpackFailure> {
        let mut tree = BundleTree::writing(root);
        for file in self.manifest.files.clone() {
            self.unpack_file(&mut tree, &file)?;
        }
        let mut written = tree
            .create(BUNDLE_MANIFEST, FILE_MODE)
            .map_err(UnpackFailure::Write)?;
        written
            .write_all(&self.manifest_bytes)
            .and_then(|()| written.sync_all())
            .map_err(UnpackFailure::Write)?;
        tree.sync_folders().map_err(UnpackFailure::Write)
    }

    fn unpack_file(
        &mut self,
        tree: &mut BundleTree<'_>,
        file: &BundleFile,
    ) -> Result<(), UnpackFailure> {
        let mode = if file.program {
            PROGRAM_MODE
        } else {
            FILE_MODE
        };
        let mut written = tree
            .create(&file.path, mode)
            .map_err(UnpackFailure::Write)?;
        let entry = self.archive.by_name(&file.path).map_err(read_failure)?;
        let mut entry = entry.take(file.size + 1);
        let mut block = vec![0; BLOCK_LEN];
        let mut hasher = Sha256::new();
        let mut done: u64 = 0;
        loop {
            let read = match entry.read(&mut block) {
                Ok(0) => break,
                Ok(read) => read,
                Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
                Err(error) => return Err(UnpackFailure::Read(error)),
            };
            hasher.update(&block[..read]);
            written
                .write_all(&block[..read])
                .map_err(UnpackFailure::Write)?;
            done += read as u64;
        }
        if done != file.size || Sha256Digest(hasher.finalize().into()) != file.sha256 {
            return Err(UnpackFailure::Refused(format!(
                "{} does not hold what the manifest lists",
                file.path
            )));
        }
        written.sync_all().map_err(UnpackFailure::Write)
    }
}

fn section_digest(launcher: &mut Sections<File>, size: u64) -> Result<Sha256Digest, UnpackFailure> {
    let mut view = launcher
        .section(WINDOW_BUNDLE_SECTION)
        .map_err(read_failure)?;
    let mut block = vec![0; BLOCK_LEN];
    let mut hasher = Sha256::new();
    let mut left = size;
    while left > 0 {
        let wanted = block.len().min(usize::try_from(left).unwrap_or(usize::MAX));
        let read = match view.read(&mut block[..wanted]) {
            Ok(0) => {
                return Err(UnpackFailure::Read(io::Error::from(
                    io::ErrorKind::UnexpectedEof,
                )));
            }
            Ok(read) => read,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(UnpackFailure::Read(error)),
        };
        hasher.update(&block[..read]);
        left -= read as u64;
    }
    Ok(Sha256Digest(hasher.finalize().into()))
}

fn declared_entries(view: &mut SectionView<'_, File>) -> Result<usize, UnpackFailure> {
    let mut record = [0; END_RECORD_LEN];
    view.seek(SeekFrom::End(-(END_RECORD_LEN as i64)))
        .and_then(|_| view.read_exact(&mut record))
        .map_err(|_| UnpackFailure::Refused("no zip end record".into()))?;
    if record[..END_RECORD.len()] != END_RECORD {
        return Err(UnpackFailure::Refused(
            "no zip end record at its end".into(),
        ));
    }
    let count = &record[END_RECORD_ENTRIES_AT..END_RECORD_ENTRIES_AT + 2];
    Ok(usize::from(u16::from_le_bytes([count[0], count[1]])))
}

fn read_manifest(
    archive: &mut ZipArchive<SectionView<'_, File>>,
) -> Result<Vec<u8>, UnpackFailure> {
    let entry = archive
        .by_name(BUNDLE_MANIFEST)
        .map_err(|error| UnpackFailure::Refused(format!("no manifest: {error}")))?;
    if entry.size() > MAX_MANIFEST_LEN {
        return Err(UnpackFailure::Refused("the manifest is too long".into()));
    }
    let mut bytes = Vec::new();
    entry
        .take(MAX_MANIFEST_LEN + 1)
        .read_to_end(&mut bytes)
        .map_err(UnpackFailure::Read)?;
    Ok(bytes)
}

fn check_entries(
    archive: &mut ZipArchive<SectionView<'_, File>>,
    manifest: &BundleManifest,
) -> Result<(), UnpackFailure> {
    let mut listed: BTreeSet<&str> = manifest
        .files
        .iter()
        .map(|file| file.path.as_str())
        .collect();
    listed.insert(BUNDLE_MANIFEST);
    let mut held = BTreeSet::new();
    for index in 0..archive.len() {
        let entry = archive.by_index_data(index).map_err(read_failure)?;
        let name = entry
            .name()
            .map_err(|error| UnpackFailure::Refused(error.to_string()))?
            .into_owned();
        if !entry.is_file() || entry.is_symlink() {
            return Err(UnpackFailure::Refused(format!("{name} is no regular file")));
        }
        let size = entry.size();
        if let Some(file) = manifest.files.iter().find(|file| file.path == name)
            && file.size != size
        {
            return Err(UnpackFailure::Refused(format!(
                "{name} holds {size} bytes, not the {} listed",
                file.size
            )));
        }
        if !held.insert(name.clone()) {
            return Err(UnpackFailure::Refused(format!("{name} twice")));
        }
    }
    if held.iter().map(String::as_str).ne(listed.iter().copied()) {
        return Err(UnpackFailure::Refused(
            "the zip's entries are not the manifest's files".into(),
        ));
    }
    Ok(())
}
