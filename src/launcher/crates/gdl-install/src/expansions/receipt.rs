//! An expansion's receipt, `expansion.json` beside its tree in the expansion's folder: which tree
//! the launcher put there, from which dump and by which launcher, how far the tree was held to
//! what it should be and when, and the digest of each manifest at the tree's top, which pins the
//! tree. The receipt describes that tree alone, so one a later launcher wrote closes that
//! expansion to this launcher and nothing else. It is made new in a staging, never written in
//! place, and read to a bound; the keys it holds beyond its own, at its top and in its source,
//! are kept through every rewrite.

use std::collections::BTreeMap;
use std::fmt::Display;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::SystemTime;

use gdl_extract::{Expansion, VerifyLevel, VerifyReport};
use gdl_files::{
    FilesError, PAYLOAD_NAMES, RelPath, Staging, is_absent, read_json_bounded, state_json,
};
use gdl_media::{ByteOrder, DiscIdentity, Sha256Digest, SheetKind, Source};
use gdl_release::Version;
use serde::{Deserialize, Serialize};
use serde_json::{Map, Value};

use super::names::EXPANSION_RECEIPT;
use crate::compat::{Access, MIN_LAUNCHER, access, stamp_of};
use crate::receipt::MAX_RECEIPT_LEN;
use crate::utc::{is_utc_text, utc_text};

/// The schema of the expansion receipts this launcher reads and writes.
pub const EXPANSION_RECEIPT_SCHEMA: u64 = 1;

/// The layout of the trees this launcher writes: what a tree of an earlier layout is refreshed to.
pub const EXPANSION_LAYOUT: u64 = 1;

/// The most bytes an expansion's receipt may hold: as many as an installation's.
pub const MAX_EXPANSION_RECEIPT_LEN: u64 = MAX_RECEIPT_LEN;

/// The most tracks a disc's receipt may list: a disc's sheet numbers its tracks from 1 to 99. An
/// install or a repair refuses a sheet that lists more before it reads the disc, so that it never
/// writes a receipt the launcher cannot read.
pub const MAX_SOURCE_TRACKS: usize = 99;

/// The first layout of a tree.
const FIRST_LAYOUT: u64 = 1;

/// The key of the layout, in a receipt's top-level object.
const LAYOUT_KEY: &str = "layout";

/// The word a disc's receipt records for a cue sheet.
const SHEET_CUE: &str = "cue";

/// The word a disc's receipt records for a GDI.
const SHEET_GDI: &str = "gdi";

/// How many hexadecimal digits a SHA-1 digest is written in.
const SHA1_HEX_DIGITS: usize = 40;

/// Every byte order a cartridge's dump keeps its words in, whose words a receipt records.
const BYTE_ORDERS: [ByteOrder; 3] = [
    ByteOrder::BigEndian,
    ByteOrder::ByteSwapped,
    ByteOrder::LittleEndian,
];

/// What pads a field of a disc's boot area, which a receipt records without it.
const BOOT_FIELD_PADDING: char = ' ';

/// How far a tree was held to what it should be when its receipt was written.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VerifiedBy {
    /// Installed from a ROM whose SHA-1 digest in the cartridge's own byte order is the one the
    /// installation's trust names.
    Cartridge,
    /// Installed from a disc whose files were held to the trust's fingerprints, or adopted from a
    /// tree held to them.
    Fingerprints,
    /// Installed from a disc held to its boot area's identity alone, under a trust that holds no
    /// fingerprints.
    Identity,
    /// Adopted from a tree held to its own manifests alone.
    Manifests,
}

impl VerifiedBy {
    /// Every level.
    pub const ALL: [VerifiedBy; 4] = [
        VerifiedBy::Cartridge,
        VerifiedBy::Fingerprints,
        VerifiedBy::Identity,
        VerifiedBy::Manifests,
    ];

    /// The level's word, as a receipt records it.
    pub fn as_str(self) -> &'static str {
        match self {
            VerifiedBy::Cartridge => "cartridge",
            VerifiedBy::Fingerprints => "fingerprints",
            VerifiedBy::Identity => "identity",
            VerifiedBy::Manifests => "manifests",
        }
    }

    /// The level `word` names exactly, as [`as_str`](VerifiedBy::as_str) gives its word.
    pub fn parse(word: &str) -> Option<VerifiedBy> {
        VerifiedBy::ALL
            .into_iter()
            .find(|level| level.as_str() == word)
    }

    /// The level a check that went as far as `level` reached.
    fn of_check(level: VerifyLevel) -> VerifiedBy {
        match level {
            VerifyLevel::Manifests => VerifiedBy::Manifests,
            VerifyLevel::Fingerprints => VerifiedBy::Fingerprints,
        }
    }
}

/// What an expansion's receipt records. The keys it holds beyond these, at its top and in its
/// source, are kept, so that what a later launcher adds survives this one's rewrite.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ExpansionReceipt {
    /// The receipt's schema: [`EXPANSION_RECEIPT_SCHEMA`] in one this launcher writes.
    pub schema: u64,
    /// The lowest launcher version allowed to change the receipt: [`MIN_LAUNCHER`] in one this
    /// launcher writes.
    pub min_launcher: String,
    /// The expansion, by its folder's name in the installation.
    pub platform: String,
    /// The layout of the tree, at least 1: [`EXPANSION_LAYOUT`] in one this launcher installs.
    pub layout: u64,
    /// The dump the tree was extracted from; none for a tree adopted as it was found. Written
    /// `null` then, never left out, and a receipt without it is no receipt this launcher wrote.
    #[serde(deserialize_with = "Option::deserialize")]
    pub source: Option<ExpansionSource>,
    /// How far the tree was held to what it should be: a [`VerifiedBy`]'s word.
    pub verified: String,
    /// The SHA-256 digest of each manifest at the tree's top, by its name there, in lower-case
    /// hexadecimal.
    pub manifests: BTreeMap<String, String>,
    /// The version of the launcher that wrote the receipt.
    pub launcher: String,
    /// When the tree was put in place, in UTC to the second, written as RFC 3339 writes a time:
    /// `2026-12-01T10:03:04Z`.
    pub installed: String,
    /// When the tree was last checked, written as `installed` is: an install's writing reads
    /// every file it writes, so it is the install's time until a check is made.
    pub checked: String,
    /// Whether the last check found the tree whole.
    pub intact: bool,
    /// The keys the receipt holds beyond these, kept as they are.
    #[serde(flatten)]
    pub other: Map<String, Value>,
}

/// The dump an expansion's tree was extracted from, by the console's kind of dump.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(untagged)]
pub enum ExpansionSource {
    /// An N64 cartridge's ROM.
    Cartridge(CartridgeSource),
    /// A Dreamcast disc, by its sheet and the tracks the sheet lists.
    Disc(DiscSource),
}

/// The ROM an N64 expansion's tree was extracted from, as the N64 extractor's manifest records
/// the dump it read.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct CartridgeSource {
    /// The dump's file name, each unpaired surrogate in it as U+FFFD.
    pub name: String,
    /// How many bytes the dump holds.
    pub size: u64,
    /// The byte order the dump keeps the cartridge's words in, as [`ByteOrder::as_str`] names it.
    pub byte_order: String,
    /// The SHA-256 digest of the dump as it was given, in lower-case hexadecimal.
    pub sha256: String,
    /// The SHA-1 digest of the ROM in the cartridge's own byte order, in lower-case hexadecimal.
    pub canonical_sha1: String,
    /// The SHA-256 digest of the ROM in that order, in lower-case hexadecimal.
    pub canonical_sha256: String,
    /// Where the dump was read from, absolute, as the launcher that read it took the path
    /// against its working folder; left out when the path is not Unicode, or once the player has
    /// the launcher forget it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub path: Option<String>,
    /// The keys the record holds beyond these, kept as they are.
    #[serde(flatten)]
    pub other: Map<String, Value>,
}

/// The disc a Dreamcast expansion's tree was extracted from.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct DiscSource {
    /// The sheet's file name, each unpaired surrogate in it as U+FFFD.
    pub name: String,
    /// The kind of sheet: `cue` or `gdi`.
    pub sheet: String,
    /// Each track's file, as the sheet spells it, and how many bytes it holds, in the sheet's
    /// order.
    pub tracks: Vec<(String, u64)>,
    /// The product number the disc's boot area was held to, without its padding.
    pub product: String,
    /// The product's version the boot area was held to, without its padding.
    pub version: String,
    /// The areas of the world the boot area was held to, without its padding.
    pub area: String,
    /// Where the sheet was read from, absolute, as the launcher that read it took the path
    /// against its working folder; left out when the path is not Unicode, or once the player has
    /// the launcher forget it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub path: Option<String>,
    /// The keys the record holds beyond these, kept as they are.
    #[serde(flatten)]
    pub other: Map<String, Value>,
}

/// What reading an expansion's receipt found.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ReceiptRead {
    /// A receipt this launcher reads and may change.
    Writable(Box<ExpansionReceipt>),
    /// A receipt a later launcher wrote, which this launcher does not interpret and changes
    /// nothing under.
    Newer(NewerPart),
}

/// What made a receipt a later launcher's.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NewerPart {
    /// Its stamp: a later schema, or a later launcher asked for.
    Stamp,
    /// Its tree's layout, later than any this launcher writes.
    Layout,
}

/// Why no expansion receipt could be read, as technical detail for logs.
#[derive(Clone, Debug, PartialEq, Eq, thiserror::Error)]
pub enum ReceiptProblem {
    /// Nothing stands at the receipt's path.
    #[error("The expansion has no receipt")]
    Missing,
    /// The receipt, or a folder above it, is a link.
    #[error("The expansion's receipt is a link or lies under one: {}", .path.display())]
    Links {
        /// The link.
        path: PathBuf,
    },
    /// The receipt is no JSON object of at most [`MAX_EXPANSION_RECEIPT_LEN`] bytes, has no
    /// stamp, or holds a field that is not what a receipt's may be.
    #[error("Unreadable expansion receipt: {detail}")]
    Unreadable {
        /// The receipt's path and what is wrong with it.
        detail: Box<str>,
    },
}

impl ReceiptProblem {
    /// The problem's stable machine name, in camelCase, for reports and logs.
    pub fn rule(&self) -> &'static str {
        match self {
            ReceiptProblem::Missing => "missing",
            ReceiptProblem::Links { .. } => "links",
            ReceiptProblem::Unreadable { .. } => "unreadable",
        }
    }
}

impl ExpansionSource {
    /// What a receipt records of the N64 ROM `source`, as identifying the dump read it, read by
    /// the path `path`, which the receipt remembers taken absolute against the working folder:
    /// `None` when `source` is no N64 ROM's.
    pub fn cartridge(source: &Source, path: &Path) -> Option<ExpansionSource> {
        let Source::N64 {
            name,
            size,
            byte_order,
            sha256,
            canonical_sha1,
            canonical_sha256,
        } = source
        else {
            return None;
        };
        Some(ExpansionSource::Cartridge(CartridgeSource {
            name: name.to_string_lossy(),
            size: *size,
            byte_order: byte_order.as_str().to_owned(),
            sha256: sha256.hex(),
            canonical_sha1: canonical_sha1.hex(),
            canonical_sha256: canonical_sha256.hex(),
            path: remembered(path),
            other: Map::new(),
        }))
    }

    /// What a receipt records of the Dreamcast disc `source`, as identifying the dump read it,
    /// its sheet's path remembered taken absolute against the working folder, with `disc`, the
    /// identity its boot area was held to: `None` when `source` is no Dreamcast
    /// disc's, or when the system showed no file for one of the tracks its sheet lists, as a
    /// disc an installation's check passed never has.
    pub fn disc(source: &Source, disc: &DiscIdentity) -> Option<ExpansionSource> {
        let Source::Dreamcast {
            sheet,
            sheet_name,
            kind,
            tracks,
        } = source
        else {
            return None;
        };
        let tracks = tracks
            .iter()
            .map(|track| track.size.map(|size| (track.name.clone(), size)))
            .collect::<Option<Vec<_>>>()?;
        Some(ExpansionSource::Disc(DiscSource {
            name: sheet_name.to_string_lossy(),
            sheet: sheet_word(*kind).to_owned(),
            tracks,
            product: boot_field(&disc.product),
            version: boot_field(&disc.version),
            area: boot_field(&disc.area),
            path: remembered(sheet),
            other: Map::new(),
        }))
    }

    /// Holds the source to what `expansion`'s receipt records: a cartridge's for N64, a disc's for
    /// Dreamcast, each field of a value of its kind. Otherwise what is wrong.
    fn holds_to(&self, expansion: Expansion) -> Result<(), String> {
        match (self, expansion) {
            (ExpansionSource::Cartridge(cartridge), Expansion::N64) => cartridge.holds(),
            (ExpansionSource::Disc(disc), Expansion::Dreamcast) => disc.holds(),
            (ExpansionSource::Cartridge(_), Expansion::Dreamcast) => {
                Err("its source is a cartridge's, not a disc's".to_owned())
            }
            (ExpansionSource::Disc(_), Expansion::N64) => {
                Err("its source is a disc's, not a cartridge's".to_owned())
            }
        }
    }
}

impl CartridgeSource {
    /// Holds the record to what a cartridge's may be. Otherwise what is wrong.
    fn holds(&self) -> Result<(), String> {
        for (key, digest) in [
            ("sha256", &self.sha256),
            ("canonicalSha256", &self.canonical_sha256),
        ] {
            if Sha256Digest::from_hex(digest).is_none() {
                return Err(format!(
                    "its source.{key} is not a SHA-256 digest in lower-case hexadecimal"
                ));
            }
        }
        if !is_hex_digest(&self.canonical_sha1, SHA1_HEX_DIGITS) {
            return Err(
                "its source.canonicalSha1 is not a SHA-1 digest in lower-case hexadecimal"
                    .to_owned(),
            );
        }
        if !BYTE_ORDERS
            .iter()
            .any(|order| order.as_str() == self.byte_order)
        {
            return Err(format!(
                "its source.byteOrder {:?} is no byte order's",
                self.byte_order
            ));
        }
        path_holds(self.path.as_deref())
    }
}

impl DiscSource {
    /// Holds the record to what a disc's may be. Otherwise what is wrong.
    fn holds(&self) -> Result<(), String> {
        if ![SHEET_CUE, SHEET_GDI].contains(&self.sheet.as_str()) {
            return Err(format!(
                "its source.sheet {:?} is no kind of sheet",
                self.sheet
            ));
        }
        if !(1..=MAX_SOURCE_TRACKS).contains(&self.tracks.len()) {
            return Err(format!(
                "its source.tracks lists {} tracks, not 1 to {MAX_SOURCE_TRACKS}",
                self.tracks.len()
            ));
        }
        path_holds(self.path.as_deref())
    }
}

impl ExpansionReceipt {
    /// The receipt of `expansion`'s tree as an install writes it: extracted from the dump
    /// `source`, held to what it should be as `verified` says, with the SHA-256 digest of each of
    /// `manifests` as the extraction wrote it, by the launcher of version `running` at `now`, in
    /// the layout `layout`. The tree's writing read every file it wrote, so that is its check,
    /// and it was whole.
    pub fn installed(
        expansion: Expansion,
        source: ExpansionSource,
        verified: VerifiedBy,
        manifests: &[(&str, Sha256Digest)],
        running: &Version,
        now: SystemTime,
        layout: u64,
    ) -> ExpansionReceipt {
        let manifests = manifests
            .iter()
            .map(|&(name, digest)| (name.to_owned(), digest.hex()));
        ExpansionReceipt::new(
            expansion,
            Some(source),
            verified,
            manifests.collect(),
            running,
            now,
            layout,
        )
    }

    /// The receipt of a tree found without one and adopted as it is, after the check `report`:
    /// no source, held to what it should be as far as the check went, with the manifests' digests
    /// as the check read them, by the launcher of version `running` at `now`, in the layout
    /// `layout`.
    pub fn adopted(
        report: &VerifyReport,
        running: &Version,
        now: SystemTime,
        layout: u64,
    ) -> ExpansionReceipt {
        let manifests = report
            .manifests
            .iter()
            .map(|(name, digest)| (name.clone(), digest.hex()));
        ExpansionReceipt {
            intact: report.is_intact(),
            ..ExpansionReceipt::new(
                report.expansion,
                None,
                VerifiedBy::of_check(report.level),
                manifests.collect(),
                running,
                now,
                layout,
            )
        }
    }

    /// Carries into this receipt the keys that `old`, the receipt it takes the place of, holds
    /// beyond a receipt's own and this one does not hold: those at its top always, and those of
    /// its source when both sources are of one kind of dump. So what a later launcher added to the
    /// receipt of a tree survives a repair, a refresh or a replace of it by this one.
    pub fn keep_unknown_keys_of(&mut self, old: &ExpansionReceipt) {
        keep_keys(&mut self.other, &old.other);
        match (&mut self.source, &old.source) {
            (Some(ExpansionSource::Cartridge(new)), Some(ExpansionSource::Cartridge(old))) => {
                keep_keys(&mut new.other, &old.other);
            }
            (Some(ExpansionSource::Disc(new)), Some(ExpansionSource::Disc(old))) => {
                keep_keys(&mut new.other, &old.other);
            }
            _ => {}
        }
    }

    /// The path of the dump the receipt remembers: a cartridge's ROM or a disc's sheet, as the
    /// launcher that read it took it; none where it remembers none.
    pub fn remembered_path(&self) -> Option<&str> {
        match &self.source {
            Some(ExpansionSource::Cartridge(cartridge)) => cartridge.path.as_deref(),
            Some(ExpansionSource::Disc(disc)) => disc.path.as_deref(),
            None => None,
        }
    }

    /// A receipt of `expansion`'s tree, written by the launcher of version `running` at `now`,
    /// which is also when the tree was last checked, and found whole.
    fn new(
        expansion: Expansion,
        source: Option<ExpansionSource>,
        verified: VerifiedBy,
        manifests: BTreeMap<String, String>,
        running: &Version,
        now: SystemTime,
        layout: u64,
    ) -> ExpansionReceipt {
        let time = utc_text(now);
        ExpansionReceipt {
            schema: EXPANSION_RECEIPT_SCHEMA,
            min_launcher: MIN_LAUNCHER.to_owned(),
            platform: expansion.as_str().to_owned(),
            layout,
            source,
            verified: verified.as_str().to_owned(),
            manifests,
            launcher: running.to_string(),
            installed: time.clone(),
            checked: time,
            intact: true,
            other: Map::new(),
        }
    }

    /// Writes the receipt into `staging` as [`EXPANSION_RECEIPT`] at its top, a file made new:
    /// the bytes the launcher's state files hold, written whole and synced to the disk, the file
    /// closed before this returns. A receipt whose JSON would take more than
    /// [`MAX_EXPANSION_RECEIPT_LEN`] bytes, which no launcher would read again, is refused as
    /// [`FilesError::TooLarge`] before anything is made, and a name already taken in the staging,
    /// a link included, as an [`std::io::ErrorKind::AlreadyExists`] error. A write that fails once
    /// the file is made leaves it to go with the staging.
    pub fn stage(&self, staging: &Staging) -> Result<(), FilesError> {
        let name = receipt_path();
        let path = name.path_under(staging.path());
        let json = state_json(self, MAX_EXPANSION_RECEIPT_LEN, &path)?;
        let mut file = staging.create_file(&name)?;
        file.write_all(&json)
            .and_then(|()| file.sync_all())
            .map_err(|source| FilesError::Io { path, source })
    }

    /// Reads the receipt at `path` as `expansion`'s, for the launcher of version `running`, which
    /// writes trees of the layout `layout`. Nothing there is [`ReceiptProblem::Missing`], a link
    /// at it or above it [`ReceiptProblem::Links`], and anything else that is no JSON object of at
    /// most [`MAX_EXPANSION_RECEIPT_LEN`] bytes with a stamp [`ReceiptProblem::Unreadable`]. A
    /// stamp of a later schema than [`EXPANSION_RECEIPT_SCHEMA`], or one that asks for a later
    /// launcher, is a later launcher's receipt, and so is one of a later layout than `layout`:
    /// neither is interpreted further. Any other receipt must hold every field a receipt has, each
    /// holding what `expansion`'s may, else it is unreadable too: the platform `expansion`'s, a
    /// layout of at least 1, a [`VerifiedBy`]'s word, a digest in lower-case hexadecimal for
    /// exactly each manifest the expansion's tree holds, a semantic version, times written as the
    /// field `installed` says, and no source or one of `expansion`'s kind of dump. Nothing is
    /// written.
    pub fn read(
        path: &Path,
        expansion: Expansion,
        running: &Version,
        layout: u64,
    ) -> Result<ReceiptRead, ReceiptProblem> {
        let object: Map<String, Value> =
            read_json_bounded(path, MAX_EXPANSION_RECEIPT_LEN).map_err(read_problem)?;
        let unreadable = |detail: &dyn Display| ReceiptProblem::Unreadable {
            detail: format!("{}: {detail}", path.display()).into(),
        };
        let stamp = stamp_of(&object).map_err(|error| unreadable(&error))?;
        if access(&stamp, EXPANSION_RECEIPT_SCHEMA, running) == Access::ReadOnly {
            return Ok(ReceiptRead::Newer(NewerPart::Stamp));
        }
        let later_layout = object
            .get(LAYOUT_KEY)
            .and_then(Value::as_u64)
            .is_some_and(|found| found > layout);
        if later_layout {
            return Ok(ReceiptRead::Newer(NewerPart::Layout));
        }
        let receipt: ExpansionReceipt =
            serde_json::from_value(Value::Object(object)).map_err(|error| unreadable(&error))?;
        receipt
            .holds_to(expansion)
            .map_err(|detail| unreadable(&detail))?;
        Ok(ReceiptRead::Writable(Box::new(receipt)))
    }

    /// Holds the receipt to what `expansion`'s may record: its platform the expansion's; a layout
    /// of at least 1; a [`VerifiedBy`]'s word; a digest in lower-case hexadecimal for exactly each
    /// manifest the expansion's tree holds; its launcher a semantic version; its times as
    /// [`utc_text`] writes them; and no source, or the source of `expansion`'s kind of dump,
    /// whose path, when it gives one, is not empty. Otherwise what is wrong, by the field.
    pub(crate) fn holds_to(&self, expansion: Expansion) -> Result<(), String> {
        if self.platform != expansion.as_str() {
            return Err(format!(
                "its platform {:?} is not {}",
                self.platform,
                expansion.as_str()
            ));
        }
        if self.layout < FIRST_LAYOUT {
            return Err(format!(
                "its layout {} is below {FIRST_LAYOUT}",
                self.layout
            ));
        }
        if VerifiedBy::parse(&self.verified).is_none() {
            return Err(format!(
                "its verified {:?} is no level a check reaches",
                self.verified
            ));
        }
        let mut expected = expansion.manifests().to_vec();
        expected.sort_unstable();
        if !self.manifests.keys().map(String::as_str).eq(expected) {
            return Err(format!(
                "its manifests name {:?}, not each of {:?}",
                self.manifests.keys().collect::<Vec<_>>(),
                expansion.manifests()
            ));
        }
        let broken = self
            .manifests
            .iter()
            .find(|(_, digest)| Sha256Digest::from_hex(digest).is_none());
        if let Some((name, _)) = broken {
            return Err(format!(
                "its manifests[{name:?}] is not a SHA-256 digest in lower-case hexadecimal"
            ));
        }
        if Version::parse(&self.launcher).is_err() {
            return Err(format!(
                "its launcher {:?} is not a semantic version",
                self.launcher
            ));
        }
        for (key, time) in [("installed", &self.installed), ("checked", &self.checked)] {
            if !is_utc_text(time) {
                return Err(format!("its {key} {time:?} is not a UTC time"));
            }
        }
        match &self.source {
            None => Ok(()),
            Some(source) => source.holds_to(expansion),
        }
    }
}

/// The receipt's name in a staging and in the expansion's folder.
fn receipt_path() -> RelPath {
    RelPath::parse(EXPANSION_RECEIPT, &PAYLOAD_NAMES)
        .expect("the receipt's name is one name the payload's rules take")
}

/// What a failed read of a receipt reports: a link as one, nothing there as no receipt, and any
/// other failure, the system's refusal among them, as a receipt that cannot be read.
fn read_problem(error: FilesError) -> ReceiptProblem {
    match error {
        FilesError::Link { path } => ReceiptProblem::Links { path },
        FilesError::Io { source, .. } if is_absent(&source) => ReceiptProblem::Missing,
        other => ReceiptProblem::Unreadable {
            detail: other.to_string().into(),
        },
    }
}

/// The path a receipt remembers a dump by: `path` taken absolute as the system takes it against
/// the working folder, so that a launcher working elsewhere later finds the same file, as text.
/// Unix keeps a `..`, which leaves whatever folder a link before it leads to; Windows folds it by
/// name, as it does when it opens the path. None when the path is empty or cannot be made
/// absolute, or is not Unicode, which a JSON string cannot hold.
fn remembered(path: &Path) -> Option<String> {
    std::path::absolute(path)
        .ok()?
        .into_os_string()
        .into_string()
        .ok()
        .filter(|text| !text.is_empty())
}

/// Puts into `into` each key of `from` that `into` does not hold, with its value.
fn keep_keys(into: &mut Map<String, Value>, from: &Map<String, Value>) {
    for (key, value) in from {
        into.entry(key.clone()).or_insert_with(|| value.clone());
    }
}

/// Refuses a remembered path that is given but empty.
fn path_holds(path: Option<&str>) -> Result<(), String> {
    match path {
        Some("") => Err("its source.path is empty".to_owned()),
        _ => Ok(()),
    }
}

/// The word a disc's receipt records for a sheet of the kind `kind`.
fn sheet_word(kind: SheetKind) -> &'static str {
    match kind {
        SheetKind::Cue => SHEET_CUE,
        SheetKind::Gdi => SHEET_GDI,
    }
}

/// A field of a disc's boot area as a receipt records it: its padding at either end dropped.
fn boot_field(field: &[u8]) -> String {
    String::from_utf8_lossy(field)
        .trim_matches(BOOT_FIELD_PADDING)
        .to_owned()
}

/// Whether `text` is a digest written as exactly `digits` lower-case hexadecimal digits.
fn is_hex_digest(text: &str, digits: usize) -> bool {
    text.len() == digits
        && text
            .bytes()
            .all(|byte| matches!(byte, b'0'..=b'9' | b'a'..=b'f'))
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::path::{Path, PathBuf};
    use std::time::{Duration, SystemTime, UNIX_EPOCH};

    use gdl_extract::{
        DISC_MANIFEST, Expansion, N64_MANIFEST, NATIVE_MANIFEST, Strictness, VerifyLevel,
        VerifyReport, check_dreamcast, check_n64, extract_dreamcast, extract_n64, verify_tree,
    };
    use gdl_files::{
        Cancel, FilesError, Job, NoProgress, PAYLOAD_NAMES, RelPath, Staging, state_json,
    };
    use gdl_fixtures::{DiscSet, Edc, expansion_rom, link_folder, symlink_file_where_allowed};
    use gdl_media::{
        ByteOrder, N64Rom, Sha1Digest, Sha256Digest, Source, SourceName, US_DISC, identify,
    };
    use gdl_release::Version;
    use serde_json::{Value, json};

    use super::{
        EXPANSION_LAYOUT, EXPANSION_RECEIPT_SCHEMA, ExpansionReceipt, ExpansionSource,
        MAX_EXPANSION_RECEIPT_LEN, MAX_SOURCE_TRACKS, NewerPart, ReceiptProblem, ReceiptRead,
        VerifiedBy, receipt_path,
    };
    use crate::compat::MIN_LAUNCHER;
    use crate::expansions::{
        DREAMCAST_STAGING_PREFIX, EXPANSION_RECEIPT, EXTRACTED, N64_STAGING_PREFIX,
    };
    use crate::receipt::MAX_RECEIPT_LEN;

    /// The most bytes an error may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// When the tests' receipts are written: 2026-12-01T10:03:04Z.
    const WRITTEN_AT: u64 = 1_796_119_384;

    /// That time as a receipt records it.
    const WRITTEN_AT_TEXT: &str = "2026-12-01T10:03:04Z";

    /// The name the tests give the N64 dump.
    const N64_DUMP: &str = "legends.z64";

    /// The folder of the test's own that the tests put their dumps in.
    const DUMPS: &str = "dumps";

    /// A name of more characters than a receipt of [`MAX_EXPANSION_RECEIPT_LEN`] bytes can hold.
    const TOO_LONG_NAME_CHARS: usize = 70_000;

    /// The version the tests run the launcher as: the first launcher's.
    fn running() -> Version {
        Version::parse(MIN_LAUNCHER).unwrap()
    }

    /// When the tests' receipts are written.
    fn written_at() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(WRITTEN_AT)
    }

    /// A job nothing cancels and nothing watches.
    fn quiet(cancel: &Cancel) -> Job<'_> {
        Job {
            cancel,
            progress: &NoProgress,
        }
    }

    /// Makes the folder `name` in `dir` and gives its path.
    fn folder_in(dir: &Path, name: &str) -> PathBuf {
        let folder = dir.join(name);
        fs::create_dir(&folder).unwrap();
        folder
    }

    /// The tree's name in the tests' stagings: the tree of an expansion that is on.
    fn tree_root() -> RelPath {
        RelPath::parse(EXTRACTED, &PAYLOAD_NAMES).unwrap()
    }

    /// A dump the tests install from, as identifying it read it, and the tree extracted from it
    /// as the extraction scripts extract it, in a staging of the test's own.
    struct Installed {
        /// Where the dump was read from: the ROM, or the disc's sheet.
        dump: PathBuf,
        /// What identifying it read.
        source: Source,
        /// The staging the tree lies in, under [`tree_root`].
        staging: Staging,
    }

    impl Installed {
        /// The SHA-256 digest of the manifest `name` at the tree's top, read from the file.
        fn manifest_digest(&self, name: &str) -> Sha256Digest {
            let tree = tree_root().path_under(self.staging.path());
            Sha256Digest::of(&fs::read(tree.join(name)).unwrap())
        }
    }

    /// Writes [`expansion_rom`] as [`N64_DUMP`] in a folder [`DUMPS`] of `dir`, identifies it, and
    /// extracts its tree into a staging in `dir`.
    fn install_n64(dir: &Path) -> Installed {
        let dumps = dir.join(DUMPS);
        fs::create_dir(&dumps).unwrap();
        let dump = dumps.join(N64_DUMP);
        fs::write(&dump, expansion_rom().bytes).unwrap();
        let source = identify(&dump).unwrap().source;
        let cancel = Cancel::default();
        let job = quiet(&cancel);
        let rom = N64Rom::open(&dump, &job).unwrap();
        let checked = check_n64(&rom, &Strictness::Script, &job).unwrap();
        let staging = Staging::create_in(dir, N64_STAGING_PREFIX).unwrap();
        extract_n64(&checked, &staging, &tree_root(), &job).unwrap();
        Installed {
            dump,
            source,
            staging,
        }
    }

    /// Writes the full disc set, with a file for its audio track, in a folder [`DUMPS`] of `dir`,
    /// identifies it by its sheet, and extracts its tree into a staging in `dir`.
    fn install_dreamcast(dir: &Path) -> Installed {
        let dumps = dir.join(DUMPS);
        fs::create_dir(&dumps).unwrap();
        let sheet = DiscSet::full(Edc::Computed)
            .with_audio_files()
            .write(&dumps)
            .unwrap();
        let source = identify(&sheet).unwrap().source;
        let cancel = Cancel::default();
        let job = quiet(&cancel);
        let mut checked = check_dreamcast(&sheet, &Strictness::Script, &job).unwrap();
        let staging = Staging::create_in(dir, DREAMCAST_STAGING_PREFIX).unwrap();
        extract_dreamcast(&mut checked, &staging, &tree_root(), &job).unwrap();
        Installed {
            dump: sheet,
            source,
            staging,
        }
    }

    /// The receipt an install of the N64 dump of `installed` writes.
    fn n64_receipt(installed: &Installed) -> ExpansionReceipt {
        let source = ExpansionSource::cartridge(&installed.source, &installed.dump).unwrap();
        let manifest = installed.manifest_digest(N64_MANIFEST);
        ExpansionReceipt::installed(
            Expansion::N64,
            source,
            VerifiedBy::Cartridge,
            &[(N64_MANIFEST, manifest)],
            &running(),
            written_at(),
            EXPANSION_LAYOUT,
        )
    }

    /// The receipt an install of the Dreamcast disc of `installed` under a trust with fingerprints
    /// writes.
    fn dreamcast_receipt(installed: &Installed) -> ExpansionReceipt {
        let source = ExpansionSource::disc(&installed.source, &US_DISC).unwrap();
        let manifests =
            [DISC_MANIFEST, NATIVE_MANIFEST].map(|name| (name, installed.manifest_digest(name)));
        ExpansionReceipt::installed(
            Expansion::Dreamcast,
            source,
            VerifiedBy::Fingerprints,
            &manifests,
            &running(),
            written_at(),
            EXPANSION_LAYOUT,
        )
    }

    /// The bytes the launcher's state files hold for `receipt`, as text.
    fn rendered(receipt: &ExpansionReceipt) -> String {
        let json = state_json(
            receipt,
            MAX_EXPANSION_RECEIPT_LEN,
            Path::new(EXPANSION_RECEIPT),
        );
        String::from_utf8(json.unwrap()).unwrap()
    }

    /// `text` as a JSON string writes it, quotes included.
    fn quoted(text: &str) -> String {
        serde_json::to_string(text).unwrap()
    }

    /// Writes `value` as the receipt of the expansion `expansion` in `dir`, in the expansion's
    /// folder there, and gives the receipt's path.
    fn write_receipt(dir: &Path, expansion: Expansion, value: &Value) -> PathBuf {
        let folder = dir.join(expansion.as_str());
        fs::create_dir_all(&folder).unwrap();
        let path = folder.join(EXPANSION_RECEIPT);
        fs::write(&path, serde_json::to_vec_pretty(value).unwrap()).unwrap();
        path
    }

    /// Reads the receipt at `path` as `expansion`'s, by the first launcher, at the current layout.
    fn read(path: &Path, expansion: Expansion) -> Result<ReceiptRead, ReceiptProblem> {
        ExpansionReceipt::read(path, expansion, &running(), EXPANSION_LAYOUT)
    }

    /// The receipt that `read` gave as one this launcher may change.
    #[track_caller]
    fn writable(read: Result<ReceiptRead, ReceiptProblem>) -> ExpansionReceipt {
        match read {
            Ok(ReceiptRead::Writable(receipt)) => *receipt,
            other => panic!("{other:?}"),
        }
    }

    /// What was wrong with the receipt `read` refused as unreadable, for the case `what` names.
    #[track_caller]
    fn unreadable(read: Result<ReceiptRead, ReceiptProblem>, what: &str) -> Box<str> {
        match read {
            Err(ReceiptProblem::Unreadable { detail }) => detail,
            other => panic!("{what}: {other:?}"),
        }
    }

    /// An N64 source of a dump named by `units`, with digests of the right form.
    fn n64_source_named(units: Vec<u16>) -> Source {
        Source::N64 {
            name: SourceName::from_units(units),
            size: 64,
            byte_order: ByteOrder::ByteSwapped,
            sha256: Sha256Digest([1; 32]),
            canonical_sha1: Sha1Digest([2; 20]),
            canonical_sha256: Sha256Digest([3; 32]),
        }
    }

    #[test]
    fn an_n64_receipt_is_byte_for_byte() {
        let dir = tempfile::tempdir().unwrap();
        let installed = install_n64(dir.path());
        let rom = fs::read(&installed.dump).unwrap();
        let size = rom.len();
        // The builder's ROM is in the cartridge's own byte order, so the dump is the ROM itself.
        let sha256 = Sha256Digest::of(&rom).hex();
        let sha1 = Sha1Digest::of(&rom).hex();
        let manifest = installed.manifest_digest(N64_MANIFEST).hex();
        let path = quoted(installed.dump.to_str().unwrap());
        let expected = format!(
            r#"{{
  "schema": 1,
  "minLauncher": "1.0.0-beta",
  "platform": "n64",
  "layout": 1,
  "source": {{
    "name": "legends.z64",
    "size": {size},
    "byteOrder": "big-endian",
    "sha256": "{sha256}",
    "canonicalSha1": "{sha1}",
    "canonicalSha256": "{sha256}",
    "path": {path}
  }},
  "verified": "cartridge",
  "manifests": {{
    "manifest.json": "{manifest}"
  }},
  "launcher": "1.0.0-beta",
  "installed": "2026-12-01T10:03:04Z",
  "checked": "2026-12-01T10:03:04Z",
  "intact": true
}}
"#
        );
        assert_eq!(rendered(&n64_receipt(&installed)), expected);
    }

    #[test]
    fn a_dreamcast_receipt_is_byte_for_byte() {
        let dir = tempfile::tempdir().unwrap();
        let installed = install_dreamcast(dir.path());
        let dumps = dir.path().join(DUMPS);
        let len = |name: &str| fs::metadata(dumps.join(name)).unwrap().len();
        let (track3, track4, track5) = (len("track3.bin"), len("track4.bin"), len("track5.bin"));
        let disc = installed.manifest_digest(DISC_MANIFEST).hex();
        let native = installed.manifest_digest(NATIVE_MANIFEST).hex();
        let path = quoted(installed.dump.to_str().unwrap());
        let expected = format!(
            r#"{{
  "schema": 1,
  "minLauncher": "1.0.0-beta",
  "platform": "dreamcast",
  "layout": 1,
  "source": {{
    "name": "full.cue",
    "sheet": "cue",
    "tracks": [
      [
        "track3.bin",
        {track3}
      ],
      [
        "track4.bin",
        {track4}
      ],
      [
        "track5.bin",
        {track5}
      ]
    ],
    "product": "T9710N",
    "version": "V1.003",
    "area": "U",
    "path": {path}
  }},
  "verified": "fingerprints",
  "manifests": {{
    "disc-manifest.json": "{disc}",
    "native-manifest.json": "{native}"
  }},
  "launcher": "1.0.0-beta",
  "installed": "2026-12-01T10:03:04Z",
  "checked": "2026-12-01T10:03:04Z",
  "intact": true
}}
"#
        );
        assert_eq!(rendered(&dreamcast_receipt(&installed)), expected);
    }

    #[test]
    fn a_receipt_tells_the_dump_it_remembers() {
        let (n64, disc) = (tempfile::tempdir().unwrap(), tempfile::tempdir().unwrap());
        let n64 = n64_receipt(&install_n64(n64.path()));
        let disc = dreamcast_receipt(&install_dreamcast(disc.path()));
        let remembering = |receipt: &ExpansionReceipt, path: Option<&str>| {
            let mut receipt = receipt.clone();
            match receipt.source.as_mut() {
                Some(ExpansionSource::Cartridge(source)) => source.path = path.map(str::to_owned),
                Some(ExpansionSource::Disc(source)) => source.path = path.map(str::to_owned),
                None => panic!("{receipt:?}"),
            }
            receipt
        };
        for receipt in [&n64, &disc] {
            let remembers = remembering(receipt, Some("/dumps/legends"));
            assert_eq!(remembers.remembered_path(), Some("/dumps/legends"));
            assert_eq!(remembering(receipt, None).remembered_path(), None);
        }
        // A tree adopted as it was found names no dump at all.
        let adopted = ExpansionReceipt {
            source: None,
            ..n64.clone()
        };
        assert_eq!(adopted.remembered_path(), None);
    }

    #[test]
    fn an_adopted_receipt_names_no_source() {
        let dir = tempfile::tempdir().unwrap();
        let installed = install_n64(dir.path());
        let cancel = Cancel::default();
        let tree = tree_root().path_under(installed.staging.path());
        let report = verify_tree(&tree, Expansion::N64, None, &quiet(&cancel)).unwrap();
        assert!(report.is_intact(), "{report:?}");
        let receipt =
            ExpansionReceipt::adopted(&report, &running(), written_at(), EXPANSION_LAYOUT);
        let manifest = installed.manifest_digest(N64_MANIFEST).hex();
        let expected = format!(
            r#"{{
  "schema": 1,
  "minLauncher": "1.0.0-beta",
  "platform": "n64",
  "layout": 1,
  "source": null,
  "verified": "manifests",
  "manifests": {{
    "manifest.json": "{manifest}"
  }},
  "launcher": "1.0.0-beta",
  "installed": "2026-12-01T10:03:04Z",
  "checked": "2026-12-01T10:03:04Z",
  "intact": true
}}
"#
        );
        assert_eq!(rendered(&receipt), expected);
        // A Dreamcast tree held to the trust's fingerprints too is adopted as so held, and one the
        // check found damaged, which no adoption takes, would not be recorded as whole.
        let digest = |byte| Sha256Digest([byte; 32]);
        let report = VerifyReport {
            expansion: Expansion::Dreamcast,
            level: VerifyLevel::Fingerprints,
            manifests: vec![
                (DISC_MANIFEST.to_owned(), digest(1)),
                (NATIVE_MANIFEST.to_owned(), digest(2)),
            ],
            checked: 0,
            bytes: 0,
            damage: Vec::new(),
            extra: Vec::new(),
        };
        let receipt =
            ExpansionReceipt::adopted(&report, &running(), written_at(), EXPANSION_LAYOUT);
        assert_eq!(receipt.platform, "dreamcast");
        assert_eq!(receipt.source, None);
        assert_eq!(receipt.verified, "fingerprints");
        assert_eq!(receipt.manifests[DISC_MANIFEST], digest(1).hex());
        assert_eq!(receipt.manifests[NATIVE_MANIFEST], digest(2).hex());
        assert!(receipt.intact);
        assert_eq!(receipt.holds_to(Expansion::Dreamcast), Ok(()));
        let damaged = VerifyReport {
            damage: vec![gdl_extract::Damage {
                path: DISC_MANIFEST.to_owned(),
                kind: gdl_extract::DamageKind::Digest,
            }],
            ..report
        };
        let receipt =
            ExpansionReceipt::adopted(&damaged, &running(), written_at(), EXPANSION_LAYOUT);
        assert!(!receipt.intact);
    }

    #[test]
    fn a_receipt_read_back_is_the_one_written() {
        let dir = tempfile::tempdir().unwrap();
        let n64 = install_n64(&folder_in(dir.path(), "n64-dump"));
        let dreamcast = install_dreamcast(&folder_in(dir.path(), "dreamcast-dump"));
        let adopted = {
            let cancel = Cancel::default();
            let tree = tree_root().path_under(n64.staging.path());
            let report = verify_tree(&tree, Expansion::N64, None, &quiet(&cancel)).unwrap();
            ExpansionReceipt::adopted(&report, &running(), written_at(), EXPANSION_LAYOUT)
        };
        for (expansion, receipt) in [
            (Expansion::N64, n64_receipt(&n64)),
            (Expansion::Dreamcast, dreamcast_receipt(&dreamcast)),
            (Expansion::N64, adopted),
        ] {
            let staging = Staging::create_in(dir.path(), N64_STAGING_PREFIX).unwrap();
            receipt.stage(&staging).unwrap();
            let path = staging.path().join(EXPANSION_RECEIPT);
            // The staged file holds the bytes the launcher's state files hold, ...
            assert_eq!(fs::read_to_string(&path).unwrap(), rendered(&receipt));
            // ... and reads back as the receipt it was, for its own expansion alone.
            assert_eq!(writable(read(&path, expansion)), receipt);
            let other = Expansion::ALL.into_iter().find(|&other| other != expansion);
            unreadable(read(&path, other.unwrap()), "the other expansion's");
            // A receipt is made new: a second one in the same staging is refused.
            match receipt.stage(&staging) {
                Err(FilesError::Io { source, .. }) => {
                    assert_eq!(source.kind(), std::io::ErrorKind::AlreadyExists);
                }
                other => panic!("{other:?}"),
            }
        }
        // Nothing there is no receipt.
        let nowhere = dir.path().join("n64").join(EXPANSION_RECEIPT);
        assert_eq!(read(&nowhere, Expansion::N64), Err(ReceiptProblem::Missing));
    }

    #[test]
    fn unknown_keys_are_kept_at_the_top_and_in_the_source() {
        let dir = tempfile::tempdir().unwrap();
        let installed = install_n64(dir.path());
        let mut value = serde_json::to_value(n64_receipt(&installed)).unwrap();
        value["laterKey"] = json!({"kept": [1, 2]});
        value["source"]["laterSourceKey"] = json!("kept too");
        let path = write_receipt(dir.path(), Expansion::N64, &value);
        let receipt = writable(read(&path, Expansion::N64));
        assert_eq!(receipt.other["laterKey"], json!({"kept": [1, 2]}));
        let Some(ExpansionSource::Cartridge(source)) = &receipt.source else {
            panic!("{:?}", receipt.source);
        };
        assert_eq!(source.other["laterSourceKey"], json!("kept too"));
        // Written again, the receipt holds every key it was read with.
        assert_eq!(serde_json::to_value(&receipt).unwrap(), value);
        // A disc's source keeps its own the same way.
        let disc = install_dreamcast(&folder_in(dir.path(), "dreamcast-dump"));
        let mut value = serde_json::to_value(dreamcast_receipt(&disc)).unwrap();
        value["source"]["laterSourceKey"] = json!(7);
        let path = write_receipt(dir.path(), Expansion::Dreamcast, &value);
        let receipt = writable(read(&path, Expansion::Dreamcast));
        let Some(ExpansionSource::Disc(source)) = &receipt.source else {
            panic!("{:?}", receipt.source);
        };
        assert_eq!(source.other["laterSourceKey"], json!(7));
        assert_eq!(serde_json::to_value(&receipt).unwrap(), value);
    }

    #[test]
    fn the_unknown_keys_of_an_old_receipt_are_carried() {
        let manifest = [(N64_MANIFEST, Sha256Digest([4; 32]))];
        let cartridge = |name: &str| {
            let source = n64_source_named(name.encode_utf16().collect());
            ExpansionSource::cartridge(&source, Path::new(name)).unwrap()
        };
        let disc = |name: &str| {
            let source = Source::Dreamcast {
                sheet: PathBuf::from(name),
                sheet_name: SourceName::from_units(name.encode_utf16().collect()),
                kind: gdl_media::SheetKind::Cue,
                tracks: vec![gdl_media::TrackFile {
                    name: "track3.bin".to_owned(),
                    mode: gdl_media::TrackMode::Mode1Raw,
                    size: Some(1),
                }],
            };
            ExpansionSource::disc(&source, &US_DISC).unwrap()
        };
        let receipt = |source: Option<ExpansionSource>, at: u64| ExpansionReceipt {
            source,
            ..ExpansionReceipt::installed(
                Expansion::N64,
                cartridge("rom.z64"),
                VerifiedBy::Cartridge,
                &manifest,
                &running(),
                UNIX_EPOCH + Duration::from_secs(at),
                EXPANSION_LAYOUT,
            )
        };
        let with_keys = |mut receipt: ExpansionReceipt| {
            receipt
                .other
                .insert("laterKey".to_owned(), json!({"kept": [1, 2]}));
            receipt
                .other
                .insert("shared".to_owned(), json!("the old one's"));
            match &mut receipt.source {
                Some(ExpansionSource::Cartridge(source)) => {
                    source
                        .other
                        .insert("laterSourceKey".to_owned(), json!("kept too"));
                }
                Some(ExpansionSource::Disc(source)) => {
                    source.other.insert("laterSourceKey".to_owned(), json!(7));
                }
                None => {}
            }
            receipt
        };
        let source_keys = |receipt: &ExpansionReceipt| match &receipt.source {
            Some(ExpansionSource::Cartridge(source)) => source.other.clone(),
            Some(ExpansionSource::Disc(source)) => source.other.clone(),
            None => serde_json::Map::new(),
        };
        // Each case: the old receipt's source, the new one's, and whether the source's keys go.
        let cases = [
            (Some(cartridge("old.z64")), Some(cartridge("new.z64")), true),
            (Some(disc("old.cue")), Some(disc("new.cue")), true),
            (None, Some(cartridge("new.z64")), false),
            (Some(cartridge("old.z64")), None, false),
            (Some(disc("old.cue")), Some(cartridge("new.z64")), false),
        ];
        for (old_source, new_source, source_carried) in cases {
            let case = format!("{old_source:?} into {new_source:?}");
            let old = with_keys(receipt(old_source, WRITTEN_AT));
            let mut new = receipt(new_source, WRITTEN_AT + 1);
            // A key the new receipt holds of its own stays as it is.
            new.other
                .insert("shared".to_owned(), json!("the new one's"));
            let before = new.clone();
            new.keep_unknown_keys_of(&old);
            // The top's keys always go, but one the new receipt holds already.
            assert_eq!(new.other["laterKey"], json!({"kept": [1, 2]}), "{case}");
            assert_eq!(new.other["shared"], json!("the new one's"), "{case}");
            assert_eq!(new.other.len(), 2, "{case}");
            let expected_source = if source_carried {
                source_keys(&old)
            } else {
                serde_json::Map::new()
            };
            assert_eq!(source_keys(&new), expected_source, "{case}");
            // Nothing else changes: the new receipt's own fields stay its own.
            let mut own = new.clone();
            own.other = before.other.clone();
            match (&mut own.source, &before.source) {
                (Some(ExpansionSource::Cartridge(own)), Some(ExpansionSource::Cartridge(was))) => {
                    own.other = was.other.clone();
                }
                (Some(ExpansionSource::Disc(own)), Some(ExpansionSource::Disc(was))) => {
                    own.other = was.other.clone();
                }
                _ => {}
            }
            assert_eq!(own, before, "{case}");
        }
        // Written, the carried keys are read back with the receipt.
        let old = with_keys(receipt(Some(cartridge("old.z64")), WRITTEN_AT));
        let mut new = receipt(Some(cartridge("new.z64")), WRITTEN_AT + 1);
        new.keep_unknown_keys_of(&old);
        let dir = tempfile::tempdir().unwrap();
        let path = write_receipt(
            dir.path(),
            Expansion::N64,
            &serde_json::to_value(&new).unwrap(),
        );
        assert_eq!(writable(read(&path, Expansion::N64)), new);
        assert!(rendered(&new).contains("\"laterSourceKey\": \"kept too\""));
    }

    #[test]
    fn a_later_stamp_or_layout_is_newer() {
        let dir = tempfile::tempdir().unwrap();
        let installed = install_n64(dir.path());
        let receipt = serde_json::to_value(n64_receipt(&installed)).unwrap();
        let changed = |key: &str, value: Value| {
            let mut changed = receipt.clone();
            changed[key] = value;
            write_receipt(dir.path(), Expansion::N64, &changed)
        };
        let later_schema = changed("schema", json!(EXPANSION_RECEIPT_SCHEMA + 1));
        let newer = Ok(ReceiptRead::Newer(NewerPart::Stamp));
        assert_eq!(read(&later_schema, Expansion::N64), newer);
        let later_launcher = changed("minLauncher", json!("9.0.0"));
        assert_eq!(read(&later_launcher, Expansion::N64), newer);
        let later_layout = changed("layout", json!(EXPANSION_LAYOUT + 1));
        let newer = Ok(ReceiptRead::Newer(NewerPart::Layout));
        assert_eq!(read(&later_layout, Expansion::N64), newer);
        // A launcher that writes that layout reads the same receipt as its own.
        let later = EXPANSION_LAYOUT + 1;
        let read_later = ExpansionReceipt::read(&later_layout, Expansion::N64, &running(), later);
        assert_eq!(writable(read_later).layout, later);
        // A later layout is judged before the fields too: its tree may hold other manifests,
        // held to a level this launcher does not know.
        let mut other_fields = receipt.clone();
        other_fields["layout"] = json!(EXPANSION_LAYOUT + 1);
        other_fields["manifests"] = json!({"layout-manifest.json": "0".repeat(64)});
        other_fields["verified"] = json!("signature");
        let path = write_receipt(dir.path(), Expansion::N64, &other_fields);
        assert_eq!(
            read(&path, Expansion::N64),
            Ok(ReceiptRead::Newer(NewerPart::Layout))
        );
        // A later stamp is judged before the fields: a later launcher's receipt is not read
        // further, whatever it holds.
        let mut strange = receipt.clone();
        strange["schema"] = json!(EXPANSION_RECEIPT_SCHEMA + 1);
        strange["platform"] = json!(7);
        strange.as_object_mut().unwrap().remove("manifests");
        let path = write_receipt(dir.path(), Expansion::N64, &strange);
        assert_eq!(
            read(&path, Expansion::N64),
            Ok(ReceiptRead::Newer(NewerPart::Stamp))
        );
        // A stamp that cannot be read is no later launcher's.
        let no_stamp = changed("minLauncher", json!("one"));
        unreadable(
            read(&no_stamp, Expansion::N64),
            "a stamp that is no version",
        );
    }

    #[test]
    fn each_broken_field_is_unreadable() {
        let dir = tempfile::tempdir().unwrap();
        let n64 = install_n64(&folder_in(dir.path(), "n64-dump"));
        let dreamcast = install_dreamcast(&folder_in(dir.path(), "dreamcast-dump"));
        let n64_value = serde_json::to_value(n64_receipt(&n64)).unwrap();
        let dreamcast_value = serde_json::to_value(dreamcast_receipt(&dreamcast)).unwrap();
        let upper = n64_value["manifests"][N64_MANIFEST]
            .as_str()
            .unwrap()
            .to_ascii_uppercase();
        let many_tracks: Vec<Value> = (0..=MAX_SOURCE_TRACKS)
            .map(|track| json!([format!("track{track}.bin"), 1]))
            .collect();
        // Each case: what it breaks, the expansion it is read as, and the receipt's changes as
        // (pointer, value), a value of `null` at a key removing the key.
        type Change = (&'static str, Value);
        let cases: Vec<(&str, Expansion, Value, Vec<Change>)> = vec![
            (
                "another platform",
                Expansion::N64,
                n64_value.clone(),
                vec![("/platform", json!("dreamcast"))],
            ),
            (
                "layout 0",
                Expansion::N64,
                n64_value.clone(),
                vec![("/layout", json!(0))],
            ),
            (
                "a layout that is no number",
                Expansion::N64,
                n64_value.clone(),
                vec![("/layout", json!("1"))],
            ),
            (
                "an unknown level",
                Expansion::N64,
                n64_value.clone(),
                vec![("/verified", json!("trust"))],
            ),
            (
                "a missing manifest",
                Expansion::N64,
                n64_value.clone(),
                vec![("/manifests", json!({}))],
            ),
            (
                "an extra manifest",
                Expansion::N64,
                n64_value.clone(),
                vec![("/manifests/extra.json", json!(upper.to_ascii_lowercase()))],
            ),
            (
                "an upper-case digest",
                Expansion::N64,
                n64_value.clone(),
                vec![("/manifests/manifest.json", json!(upper))],
            ),
            (
                "a launcher that is no version",
                Expansion::N64,
                n64_value.clone(),
                vec![("/launcher", json!("1.0"))],
            ),
            (
                "a time with a space",
                Expansion::N64,
                n64_value.clone(),
                vec![("/installed", json!("2026-12-01 10:03:04Z"))],
            ),
            (
                "a check's time with an offset",
                Expansion::N64,
                n64_value.clone(),
                vec![("/checked", json!("2026-12-01T10:03:04+00:00"))],
            ),
            (
                "an intact that is no flag",
                Expansion::N64,
                n64_value.clone(),
                vec![("/intact", json!("yes"))],
            ),
            (
                "no source given",
                Expansion::N64,
                n64_value.clone(),
                vec![("/source", Value::Null)],
            ),
            (
                "a cartridge source on a Dreamcast receipt",
                Expansion::Dreamcast,
                n64_value.clone(),
                vec![
                    ("/platform", json!("dreamcast")),
                    ("/manifests", dreamcast_value["manifests"].clone()),
                ],
            ),
            (
                "a disc source on an N64 receipt",
                Expansion::N64,
                dreamcast_value.clone(),
                vec![
                    ("/platform", json!("n64")),
                    ("/manifests", n64_value["manifests"].clone()),
                ],
            ),
            (
                "a source of neither kind",
                Expansion::N64,
                n64_value.clone(),
                vec![("/source", json!({"name": "x"}))],
            ),
            (
                "an unknown byte order",
                Expansion::N64,
                n64_value.clone(),
                vec![("/source/byteOrder", json!("middle-endian"))],
            ),
            (
                "a short SHA-1",
                Expansion::N64,
                n64_value.clone(),
                vec![(
                    "/source/canonicalSha1",
                    n64_value["source"]["sha256"].clone(),
                )],
            ),
            (
                "a short SHA-256",
                Expansion::N64,
                n64_value.clone(),
                vec![(
                    "/source/sha256",
                    n64_value["source"]["canonicalSha1"].clone(),
                )],
            ),
            (
                "a short canonical SHA-256",
                Expansion::N64,
                n64_value.clone(),
                vec![(
                    "/source/canonicalSha256",
                    n64_value["source"]["canonicalSha1"].clone(),
                )],
            ),
            (
                "an empty path",
                Expansion::N64,
                n64_value.clone(),
                vec![("/source/path", json!(""))],
            ),
            (
                "an unknown sheet",
                Expansion::Dreamcast,
                dreamcast_value.clone(),
                vec![("/source/sheet", json!("toc"))],
            ),
            (
                "no tracks",
                Expansion::Dreamcast,
                dreamcast_value.clone(),
                vec![("/source/tracks", json!([]))],
            ),
            (
                "100 tracks",
                Expansion::Dreamcast,
                dreamcast_value.clone(),
                vec![("/source/tracks", json!(many_tracks))],
            ),
            (
                "a disc's empty path",
                Expansion::Dreamcast,
                dreamcast_value.clone(),
                vec![("/source/path", json!(""))],
            ),
        ];
        for (what, expansion, mut value, changes) in cases {
            for (pointer, changed) in changes {
                set_at(&mut value, pointer, changed);
            }
            let path = write_receipt(dir.path(), expansion, &value);
            let detail = unreadable(read(&path, expansion), what);
            assert!(
                detail.starts_with(&*path.display().to_string()),
                "{what}: {detail}"
            );
        }
        // Not JSON, no object, and no stamp are as unreadable.
        for (what, bytes) in [
            ("not JSON", &b"{"[..]),
            ("an array", &b"[]"[..]),
            ("no stamp", &b"{}"[..]),
        ] {
            let path = dir.path().join("n64").join(EXPANSION_RECEIPT);
            fs::write(&path, bytes).unwrap();
            unreadable(read(&path, Expansion::N64), what);
        }
    }

    /// Sets the value at `pointer` in `value` to `changed`, as a JSON pointer names a place, a
    /// key made where its object has none; `null` removes the key instead.
    fn set_at(value: &mut Value, pointer: &str, changed: Value) {
        let (parent, key) = pointer.rsplit_once('/').unwrap();
        let object = value
            .pointer_mut(parent)
            .and_then(Value::as_object_mut)
            .unwrap_or_else(|| panic!("no object at {parent:?}"));
        if changed.is_null() {
            object.remove(key);
        } else {
            object.insert(key.to_owned(), changed);
        }
    }

    #[test]
    fn a_lone_surrogate_name_is_written_lossily() {
        let units = vec![u16::from(b'a'), 0xD800, u16::from(b'b')];
        let source = n64_source_named(units);
        let dump = Path::new("dumps").join("named");
        let Some(ExpansionSource::Cartridge(cartridge)) =
            ExpansionSource::cartridge(&source, &dump)
        else {
            panic!("an N64 ROM's source is a cartridge's");
        };
        assert_eq!(cartridge.name, "a\u{FFFD}b");
        assert_eq!(cartridge.byte_order, "byte-swapped");
        // Each digest goes to its own field, which a ROM in the cartridge's own order, whose two
        // SHA-256 digests are one, cannot show.
        assert_eq!(cartridge.size, 64);
        assert_eq!(cartridge.sha256, Sha256Digest([1; 32]).hex());
        assert_eq!(cartridge.canonical_sha1, Sha1Digest([2; 20]).hex());
        assert_eq!(cartridge.canonical_sha256, Sha256Digest([3; 32]).hex());
        let receipt = ExpansionReceipt::installed(
            Expansion::N64,
            ExpansionSource::Cartridge(cartridge),
            VerifiedBy::Cartridge,
            &[(N64_MANIFEST, Sha256Digest([4; 32]))],
            &running(),
            written_at(),
            EXPANSION_LAYOUT,
        );
        assert!(rendered(&receipt).contains("\"name\": \"a\u{FFFD}b\""));
        assert_eq!(receipt.holds_to(Expansion::N64), Ok(()));
    }

    #[test]
    fn a_path_that_is_not_unicode_is_not_remembered() {
        let source = n64_source_named("rom.z64".encode_utf16().collect());
        let dir = tempfile::tempdir().unwrap();
        let dump = dir.path().join(not_unicode_name());
        let Some(ExpansionSource::Cartridge(cartridge)) =
            ExpansionSource::cartridge(&source, &dump)
        else {
            panic!("an N64 ROM's source is a cartridge's");
        };
        assert_eq!(cartridge.path, None);
        let receipt = ExpansionReceipt::installed(
            Expansion::N64,
            ExpansionSource::Cartridge(cartridge),
            VerifiedBy::Cartridge,
            &[(N64_MANIFEST, Sha256Digest([4; 32]))],
            &running(),
            written_at(),
            EXPANSION_LAYOUT,
        );
        let written = rendered(&receipt);
        assert!(!written.contains("\"path\""), "{written}");
        // Left out, the path is read back as none: the receipt is still one this launcher wrote.
        let path = write_receipt(
            dir.path(),
            Expansion::N64,
            &serde_json::from_str(&written).unwrap(),
        );
        assert_eq!(writable(read(&path, Expansion::N64)), receipt);
        // A disc whose sheet's path is not Unicode remembers no path either.
        let disc = Source::Dreamcast {
            sheet: dir.path().join(not_unicode_name()),
            sheet_name: SourceName::from_units("disc.cue".encode_utf16().collect()),
            kind: gdl_media::SheetKind::Cue,
            tracks: vec![gdl_media::TrackFile {
                name: "track3.bin".to_owned(),
                mode: gdl_media::TrackMode::Mode1Raw,
                size: Some(1),
            }],
        };
        let Some(ExpansionSource::Disc(disc)) = ExpansionSource::disc(&disc, &US_DISC) else {
            panic!("a Dreamcast disc's source is a disc's");
        };
        assert_eq!(disc.path, None);
    }

    /// A file name that is not Unicode: a byte that is no part of UTF-8 on Unix, then `.z64`.
    #[cfg(unix)]
    fn not_unicode_name() -> std::ffi::OsString {
        use std::os::unix::ffi::OsStringExt;

        std::ffi::OsString::from_vec(vec![0xFF, 0x2E, 0x7A, 0x36, 0x34])
    }

    /// A file name that is not Unicode: an unpaired surrogate on Windows, then `.z64`.
    #[cfg(windows)]
    fn not_unicode_name() -> std::ffi::OsString {
        use std::os::windows::ffi::OsStringExt;

        let mut units = vec![0xD800];
        units.extend(".z64".encode_utf16());
        std::ffi::OsString::from_wide(&units)
    }

    #[test]
    fn a_dump_named_against_the_working_folder_is_remembered_absolute() {
        // A later launcher, working in another folder, must find the dump where this one read
        // it. Unix keeps a `..`, which leaves whatever folder a link before it leads to; Windows
        // folds it by name, as it does when it opens the path.
        let working = std::env::current_dir().unwrap();
        let relative = |name: &str| Path::new(DUMPS).join("..").join(name);
        let absolute = |name: &str| {
            if cfg!(windows) {
                working.join(name)
            } else {
                working.join(relative(name))
            }
        };
        let source = n64_source_named("rom.z64".encode_utf16().collect());
        let Some(ExpansionSource::Cartridge(cartridge)) =
            ExpansionSource::cartridge(&source, &relative("rom.z64"))
        else {
            panic!("an N64 ROM's source is a cartridge's");
        };
        assert_eq!(cartridge.path.as_deref(), absolute("rom.z64").to_str());
        let disc = Source::Dreamcast {
            sheet: relative("disc.cue"),
            sheet_name: SourceName::from_units("disc.cue".encode_utf16().collect()),
            kind: gdl_media::SheetKind::Cue,
            tracks: vec![gdl_media::TrackFile {
                name: "track3.bin".to_owned(),
                mode: gdl_media::TrackMode::Mode1Raw,
                size: Some(1),
            }],
        };
        let Some(ExpansionSource::Disc(disc)) = ExpansionSource::disc(&disc, &US_DISC) else {
            panic!("a Dreamcast disc's source is a disc's");
        };
        assert_eq!(disc.path.as_deref(), absolute("disc.cue").to_str());
        // A path given absolute is remembered as it was given.
        let dir = tempfile::tempdir().unwrap();
        let dump = dir.path().join(DUMPS).join(N64_DUMP);
        let Some(ExpansionSource::Cartridge(cartridge)) =
            ExpansionSource::cartridge(&source, &dump)
        else {
            panic!("an N64 ROM's source is a cartridge's");
        };
        assert_eq!(cartridge.path.as_deref(), dump.to_str());
    }

    #[test]
    fn a_source_is_made_only_from_its_own_kind_of_dump() {
        let n64 = n64_source_named("rom.z64".encode_utf16().collect());
        let path = Path::new("rom.z64");
        assert!(ExpansionSource::disc(&n64, &US_DISC).is_none());
        let disc = Source::Dreamcast {
            sheet: PathBuf::from("disc.gdi"),
            sheet_name: SourceName::from_units("disc.gdi".encode_utf16().collect()),
            kind: gdl_media::SheetKind::Gdi,
            tracks: vec![
                gdl_media::TrackFile {
                    name: "track01.bin".to_owned(),
                    mode: gdl_media::TrackMode::Mode1Raw,
                    size: Some(2352),
                },
                gdl_media::TrackFile {
                    name: "track02.raw".to_owned(),
                    mode: gdl_media::TrackMode::Audio,
                    size: Some(4704),
                },
            ],
        };
        assert!(ExpansionSource::cartridge(&disc, path).is_none());
        let Some(ExpansionSource::Disc(record)) = ExpansionSource::disc(&disc, &US_DISC) else {
            panic!("a Dreamcast disc's source is a disc's");
        };
        assert_eq!(record.sheet, "gdi");
        assert_eq!(
            record.tracks,
            [
                ("track01.bin".to_owned(), 2352),
                ("track02.raw".to_owned(), 4704)
            ]
        );
        let absolute = std::env::current_dir().unwrap().join("disc.gdi");
        assert_eq!(record.path.as_deref(), absolute.to_str());
        // A track the system showed no file for leaves nothing a receipt could record.
        let Source::Dreamcast {
            mut tracks,
            sheet,
            sheet_name,
            kind,
        } = disc
        else {
            unreachable!();
        };
        tracks[1].size = None;
        let missing = Source::Dreamcast {
            sheet,
            sheet_name,
            kind,
            tracks,
        };
        assert!(ExpansionSource::disc(&missing, &US_DISC).is_none());
        let unread = Source::Unread;
        assert!(ExpansionSource::cartridge(&unread, path).is_none());
        assert!(ExpansionSource::disc(&unread, &US_DISC).is_none());
    }

    #[test]
    fn the_receipts_relative_path_parses() {
        let path = receipt_path();
        assert_eq!(path.as_str(), EXPANSION_RECEIPT);
        assert_eq!(path.depth(), 1);
    }

    #[test]
    fn a_receipt_past_its_bound_is_refused_before_it_is_staged() {
        assert_eq!(MAX_EXPANSION_RECEIPT_LEN, MAX_RECEIPT_LEN);
        let dir = tempfile::tempdir().unwrap();
        let source = n64_source_named("x".repeat(TOO_LONG_NAME_CHARS).encode_utf16().collect());
        let source = ExpansionSource::cartridge(&source, Path::new("rom.z64")).unwrap();
        let receipt = ExpansionReceipt::installed(
            Expansion::N64,
            source,
            VerifiedBy::Cartridge,
            &[(N64_MANIFEST, Sha256Digest([4; 32]))],
            &running(),
            written_at(),
            EXPANSION_LAYOUT,
        );
        let staging = Staging::create_in(dir.path(), N64_STAGING_PREFIX).unwrap();
        match receipt.stage(&staging) {
            Err(FilesError::TooLarge { path, limit }) => {
                assert_eq!(path, staging.path().join(EXPANSION_RECEIPT));
                assert_eq!(limit, MAX_EXPANSION_RECEIPT_LEN);
            }
            other => panic!("{other:?}"),
        }
        // Nothing was made.
        assert_eq!(fs::read_dir(staging.path()).unwrap().count(), 0);
        // A receipt as long, read, is refused to its bound too.
        let mut value = serde_json::to_value(&receipt).unwrap();
        value["source"]["name"] = json!("x".repeat(TOO_LONG_NAME_CHARS));
        let path = write_receipt(dir.path(), Expansion::N64, &value);
        unreadable(read(&path, Expansion::N64), "a receipt past its bound");
    }

    #[test]
    fn a_link_at_the_receipt_is_refused() {
        let dir = tempfile::tempdir().unwrap();
        let installed = install_n64(dir.path());
        let receipt = serde_json::to_value(n64_receipt(&installed)).unwrap();
        // The receipt where it is read through a folder that is a link: a junction on Windows.
        let real = dir.path().join("real");
        let written = write_receipt(&real, Expansion::N64, &receipt);
        let root = dir.path().join("root");
        fs::create_dir(&root).unwrap();
        let linked = root.join(Expansion::N64.as_str());
        link_folder(&linked, &real.join(Expansion::N64.as_str())).unwrap();
        let path = linked.join(EXPANSION_RECEIPT);
        assert_eq!(
            read(&path, Expansion::N64),
            Err(ReceiptProblem::Links { path: linked })
        );
        // The receipt itself a link, where the system lets this account make one.
        let folder = dir.path().join("other").join(Expansion::N64.as_str());
        fs::create_dir_all(&folder).unwrap();
        let link = folder.join(EXPANSION_RECEIPT);
        if symlink_file_where_allowed(&link, &written) {
            assert_eq!(
                read(&link, Expansion::N64),
                Err(ReceiptProblem::Links { path: link })
            );
        }
    }

    #[test]
    fn each_problem_has_its_rule_and_is_small() {
        let problems = [
            (ReceiptProblem::Missing, "missing"),
            (
                ReceiptProblem::Links {
                    path: PathBuf::from("n64"),
                },
                "links",
            ),
            (
                ReceiptProblem::Unreadable {
                    detail: "expansion.json: not JSON".into(),
                },
                "unreadable",
            ),
        ];
        for (problem, rule) in problems {
            assert_eq!(problem.rule(), rule);
            assert!(!problem.to_string().is_empty());
        }
        assert!(size_of::<ReceiptProblem>() <= MOST_ERROR_BYTES);
    }

    #[test]
    fn each_level_has_its_word() {
        let words = VerifiedBy::ALL.map(VerifiedBy::as_str);
        assert_eq!(
            words,
            ["cartridge", "fingerprints", "identity", "manifests"]
        );
        for level in VerifiedBy::ALL {
            assert_eq!(VerifiedBy::parse(level.as_str()), Some(level));
        }
        assert_eq!(VerifiedBy::parse("Cartridge"), None);
        assert_eq!(VerifiedBy::parse(""), None);
        assert_eq!(
            VerifiedBy::of_check(VerifyLevel::Manifests),
            VerifiedBy::Manifests
        );
        assert_eq!(
            VerifiedBy::of_check(VerifyLevel::Fingerprints),
            VerifiedBy::Fingerprints
        );
    }

    #[test]
    fn a_receipt_is_written_at_the_receipts_own_schema_and_the_first_launchers_stamp() {
        let dir = tempfile::tempdir().unwrap();
        let installed = install_n64(dir.path());
        let launcher = Version::parse("1.2.3-beta.4").unwrap();
        let later = UNIX_EPOCH + Duration::from_secs(WRITTEN_AT + 1);
        let source = ExpansionSource::cartridge(&installed.source, &installed.dump).unwrap();
        let receipt = ExpansionReceipt::installed(
            Expansion::N64,
            source,
            VerifiedBy::Cartridge,
            &[(N64_MANIFEST, installed.manifest_digest(N64_MANIFEST))],
            &launcher,
            later,
            EXPANSION_LAYOUT + 1,
        );
        assert_eq!(receipt.schema, EXPANSION_RECEIPT_SCHEMA);
        assert_eq!(receipt.min_launcher, MIN_LAUNCHER);
        assert_eq!(receipt.launcher, "1.2.3-beta.4");
        assert_eq!(receipt.layout, EXPANSION_LAYOUT + 1);
        assert_eq!(receipt.installed, "2026-12-01T10:03:05Z");
        assert_eq!(receipt.checked, receipt.installed);
        assert_ne!(receipt.installed, WRITTEN_AT_TEXT);
        assert!(receipt.intact);
        assert!(receipt.other.is_empty());
    }
}
