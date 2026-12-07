//! The fingerprints a GameCube disc's installed files are held to: for each pressing of the USA
//! disc, the SHA-256 of every file under `Gauntlet` and `carddemo` beside the SHA-256 of its disc
//! path. They hold no name, size or byte of the disc. They are read as the fingerprint writer,
//! scripts/assets/gamecube_fingerprints.py, writes them, each set's rows held in the
//! [`DigestTable`] every reader of such rows keeps them in. A plan holds the disc's files to them
//! by their names, and the copy each file's bytes as it is made.

use std::collections::BTreeSet;
#[cfg(any(test, feature = "test-hooks"))]
use std::io;
use std::sync::{Arc, OnceLock};

use gdl_extract::{DigestTable, FingerprintRow, FingerprintRule, FingerprintsError};
#[cfg(any(test, feature = "test-hooks"))]
use gdl_files::{Cancel, Job, NoProgress};
#[cfg(any(test, feature = "test-hooks"))]
use gdl_media::{DiscEntryKind, GameCubeImage};
use gdl_media::{MAX_DISC_ENTRIES, MAX_REVISION, Sha256Digest, US_GAME_ID};
use serde::Deserialize;

use super::InstallError;

/// The format GameCube fingerprints are written in.
pub const GAMECUBE_FINGERPRINTS_FORMAT: &str = "gdl-gamecube-fingerprints";

/// The version of that format the launcher reads.
pub const GAMECUBE_FINGERPRINTS_VERSION: u64 = 1;

/// The most sets a file may hold: one for each pressing of the disc, with room to spare.
pub const MAX_FINGERPRINT_SETS: usize = 4;

/// The disc number the USA disc's header gives: the game's one disc.
const US_DISC_NUMBER: u64 = 0;

/// The USA disc's fingerprints the launcher carries, as the fingerprint writer took them from a
/// trusted extraction of the disc.
const COMMITTED: &str = include_str!(concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/fingerprints/gamecube-us.json"
));

/// What a disc's files are held to: one table per pressing, each of the SHA-256 of every file the
/// install copies under the SHA-256 of its disc path. A disc matches when its files match one
/// table entirely.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DiscTrust {
    /// The tables, in the order the file gives their sets.
    sets: Arc<[DigestTable]>,
}

/// Fingerprints as the fingerprint writer writes them. Keys it does not know are passed over.
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Written {
    /// The format they are written in.
    format: String,
    /// The version of that format.
    version: u64,
    /// The game ID the disc's header begins with.
    game_id: String,
    /// The disc's number among the game's discs.
    disc_number: u64,
    /// A set for each pressing.
    sets: Vec<WrittenSet>,
}

/// A pressing's set as the writer writes it. Keys it does not know are passed over.
#[derive(Deserialize)]
struct WrittenSet {
    /// The revision of the disc the set was taken from, as its header gives it.
    revision: u64,
    /// The fingerprints, in the order of their path digests.
    files: Vec<FingerprintRow>,
}

impl DiscTrust {
    /// The fingerprints `text` holds, read as the fingerprint writer writes them: of
    /// [`GAMECUBE_FINGERPRINTS_FORMAT`] at [`GAMECUBE_FINGERPRINTS_VERSION`], for the USA disc's
    /// game ID and disc number and for revisions the game was pressed as; at least one set and at
    /// most [`MAX_FINGERPRINT_SETS`]; and in each set at least one row and at most
    /// [`MAX_DISC_ENTRIES`], each two digests of 64 lowercase hexadecimal digits, with no path
    /// digest twice. Refused by the first of these the text breaks, in that order, once it has
    /// been read as JSON of the writer's shape: the sets counted before any row is looked at, then
    /// each set in turn.
    pub fn parse(text: &str) -> Result<DiscTrust, DiscTrustError> {
        let written: Written =
            serde_json::from_str(text).map_err(|error| DiscTrustError::Json {
                detail: error.to_string().into(),
            })?;
        if written.format != GAMECUBE_FINGERPRINTS_FORMAT {
            return Err(DiscTrustError::Format);
        }
        if written.version != GAMECUBE_FINGERPRINTS_VERSION {
            return Err(DiscTrustError::Version);
        }
        let pressed = written
            .sets
            .iter()
            .all(|set| set.revision <= u64::from(MAX_REVISION));
        if written.game_id.as_bytes() != US_GAME_ID
            || written.disc_number != US_DISC_NUMBER
            || !pressed
        {
            return Err(DiscTrustError::Identity);
        }
        if written.sets.len() > MAX_FINGERPRINT_SETS {
            return Err(DiscTrustError::TooMany);
        }
        if written.sets.is_empty() {
            return Err(DiscTrustError::Empty);
        }
        let sets = written
            .sets
            .iter()
            .enumerate()
            .map(|(set, written)| {
                let table = DigestTable::from_rows(&written.files, MAX_DISC_ENTRIES)
                    .map_err(|error| DiscTrustError::of_rows(set, error))?;
                if table.is_empty() {
                    return Err(DiscTrustError::Empty);
                }
                Ok(table)
            })
            .collect::<Result<Arc<[DigestTable]>, DiscTrustError>>()?;
        Ok(DiscTrust { sets })
    }

    /// The USA disc's sets, which the launcher carries, read once. Panics only when the file it
    /// carries them in is malformed, which a test rules out.
    pub fn committed() -> DiscTrust {
        static TRUST: OnceLock<DiscTrust> = OnceLock::new();
        TRUST
            .get_or_init(|| {
                DiscTrust::parse(COMMITTED).expect("the committed fingerprints are well formed")
            })
            .clone()
    }

    /// The sets the launcher holds a player's disc to: the committed ones, and in a build with
    /// the test hooks the fixtures' discs' instead, which no player's disc matches.
    pub fn shipped() -> DiscTrust {
        #[cfg(feature = "test-hooks")]
        {
            DiscTrust::parse(gdl_fixtures::GAMECUBE_FIXTURE_FINGERPRINTS)
                .expect("the fixtures' fingerprints are well formed")
        }
        #[cfg(not(feature = "test-hooks"))]
        {
            DiscTrust::committed()
        }
    }

    /// The one set of the disc a test installs, read from the image itself: the digest of every
    /// file of its `Gauntlet` and `carddemo` trees, as an install's copy of the file gives it,
    /// under the digest of its path as the disc spells it. Panics when a file cannot be read, or
    /// when the files break the bounds a written set is held to.
    #[cfg(any(test, feature = "test-hooks"))]
    pub fn of_image(image: &mut GameCubeImage) -> DiscTrust {
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let entries = image.entries().to_vec();
        let rows: Vec<FingerprintRow> = entries
            .iter()
            .filter(|entry| matches!(entry.kind, DiscEntryKind::File { .. }))
            .map(|entry| {
                let digest = image
                    .copy(entry, &mut io::sink(), &job)
                    .expect("the disc a test installs reads whole");
                FingerprintRow {
                    path_sha256: DigestTable::path_key(entry.path.as_str()).hex(),
                    sha256: digest.hex(),
                }
            })
            .collect();
        let table = DigestTable::from_rows(&rows, MAX_DISC_ENTRIES)
            .expect("a disc's files are within a set's bounds and each has a path of its own");
        DiscTrust {
            sets: Arc::from([table]),
        }
    }

    /// The sets whose files are exactly those the disc's file paths `paths` name, each held by
    /// the digest of its path, from which an install's copy then holds each file's digest. With
    /// none, the disc is refused as the first of these finds it: the first of `paths` that no set
    /// holds, as [`FingerprintRule::Missing`] naming it; else the first fingerprint, set by set,
    /// of a file the disc lacks, as [`FingerprintRule::Unexpected`] naming its path digest in
    /// lowercase hexadecimal; else, every set's files being the disc's but none holding them all,
    /// the first of `paths` that the first set does not hold, as [`FingerprintRule::Missing`].
    pub fn candidates<'a>(
        &self,
        paths: impl IntoIterator<Item = &'a str>,
    ) -> Result<Candidates, InstallError> {
        let paths: Vec<&str> = paths.into_iter().collect();
        let keys: BTreeSet<Sha256Digest> = paths
            .iter()
            .map(|path| DigestTable::path_key(path))
            .collect();
        let sets: Vec<usize> = self
            .sets
            .iter()
            .enumerate()
            .filter(|(_, set)| set.keys().eq(keys.iter()))
            .map(|(index, _)| index)
            .collect();
        if !sets.is_empty() {
            return Ok(Candidates { sets });
        }
        let held_by_none = paths
            .iter()
            .copied()
            .find(|path| self.sets.iter().all(|set| set.get(path).is_none()));
        if let Some(path) = held_by_none {
            return Err(refused(FingerprintRule::Missing, path));
        }
        let lacked = self
            .sets
            .iter()
            .flat_map(DigestTable::keys)
            .find(|key| !keys.contains(key));
        if let Some(key) = lacked {
            return Err(refused(FingerprintRule::Unexpected, &key.hex()));
        }
        // Each set's files are all on the disc, so the first set, which is not the disc's, lacks
        // one of the disc's files.
        let first = &self.sets[0];
        let path = paths
            .iter()
            .copied()
            .find(|path| first.get(path).is_none())
            .expect("a set of the disc's files but not all of them lacks one");
        Err(refused(FingerprintRule::Missing, path))
    }
}

/// The sets of a [`DiscTrust`] that a disc still matches as its files are copied: made from the
/// trust by an install for each run, and never kept in a plan.
#[derive(Debug)]
pub struct Candidates {
    /// Where each set still matched stands among the trust's sets, in their order.
    sets: Vec<usize>,
}

impl Candidates {
    /// Keeps the sets of `trust`, the trust these were made from, in which the file at the disc
    /// path `path` has the digest `digest`. Refused as [`FingerprintRule::Digest`] naming `path`
    /// when none is left.
    pub fn hold(
        &mut self,
        trust: &DiscTrust,
        path: &str,
        digest: Sha256Digest,
    ) -> Result<(), InstallError> {
        self.sets
            .retain(|&set| trust.sets.get(set).and_then(|table| table.get(path)) == Some(digest));
        if self.sets.is_empty() {
            return Err(refused(FingerprintRule::Digest, path));
        }
        Ok(())
    }
}

/// A disc refused by the fingerprint rule `rule` at `path`: a file's disc path, or a path digest.
fn refused(rule: FingerprintRule, path: &str) -> InstallError {
    InstallError::Fingerprint {
        path: path.into(),
        rule,
    }
}

/// Why fingerprints were refused.
#[derive(Debug, thiserror::Error)]
pub enum DiscTrustError {
    /// The text is not JSON, or not of the shape fingerprints are written in: a field is missing
    /// or of another kind.
    #[error("the fingerprints are not written as their format writes them: {detail}")]
    Json {
        /// What the JSON reader said.
        detail: Box<str>,
    },
    /// They are written in another format.
    #[error("the fingerprints are not of the format {format}", format = GAMECUBE_FINGERPRINTS_FORMAT)]
    Format,
    /// They are written in another version of the format.
    #[error(
        "the fingerprints are not of version {version} of their format",
        version = GAMECUBE_FINGERPRINTS_VERSION
    )]
    Version,
    /// They are for another game ID or disc number, or a set is for a revision the game was never
    /// pressed as.
    #[error("the fingerprints are for another disc")]
    Identity,
    /// There are more sets than [`MAX_FINGERPRINT_SETS`], or a set holds more rows than
    /// [`MAX_DISC_ENTRIES`].
    #[error(
        "there are more than {sets} sets of fingerprints, or more than {rows} in a set",
        sets = MAX_FINGERPRINT_SETS,
        rows = MAX_DISC_ENTRIES
    )]
    TooMany,
    /// A row's path digest or file digest is not 64 lowercase hexadecimal digits.
    #[error(
        "fingerprint {row} of set {set} does not hold two SHA-256 digests in lowercase hexadecimal"
    )]
    Digest {
        /// Where the set stands among the sets, counted from nought.
        set: usize,
        /// Where the row stands among the set's rows, counted from nought.
        row: usize,
    },
    /// Two fingerprints of a set are kept under one path digest.
    #[error("two fingerprints of set {set} are kept under one path digest: {key}")]
    Duplicate {
        /// Where the set stands among the sets, counted from nought.
        set: usize,
        /// That digest, in lowercase hexadecimal.
        key: Box<str>,
    },
    /// There is no set, or a set holds no fingerprint.
    #[error("the fingerprints hold no set, or a set without a fingerprint")]
    Empty,
}

impl DiscTrustError {
    /// The refusal's stable machine name, in camelCase, for reports and logs.
    pub fn rule(&self) -> &'static str {
        match self {
            DiscTrustError::Json { .. } => "json",
            DiscTrustError::Format => "format",
            DiscTrustError::Version => "version",
            DiscTrustError::Identity => "identity",
            DiscTrustError::TooMany => "tooMany",
            DiscTrustError::Digest { .. } => "digest",
            DiscTrustError::Duplicate { .. } => "duplicate",
            DiscTrustError::Empty => "empty",
        }
    }

    /// The refusal of the set at `set` that the table's own refusal `error` of its rows gives:
    /// too many of them, a row that is not two digests, or a path digest given twice. The table
    /// refuses rows by nothing else; its own words for too many name another reader's bound, and
    /// are not passed on.
    fn of_rows(set: usize, error: FingerprintsError) -> DiscTrustError {
        match error {
            FingerprintsError::Digest { row } => DiscTrustError::Digest { set, row },
            FingerprintsError::Duplicate { key } => DiscTrustError::Duplicate { set, key },
            FingerprintsError::TooMany { .. }
            | FingerprintsError::Json { .. }
            | FingerprintsError::Format
            | FingerprintsError::Version
            | FingerprintsError::Identity
            | FingerprintsError::NoBootArea => DiscTrustError::TooMany,
        }
    }
}

#[cfg(test)]
mod tests {
    use std::collections::{BTreeMap, BTreeSet};
    use std::fs;
    use std::sync::Arc;

    use gdl_extract::{DigestTable, FingerprintRow, FingerprintRule, FingerprintsError};
    use gdl_files::{Cancel, Job, NoProgress};
    use gdl_fixtures::{
        GAMECUBE_FIXTURE_FINGERPRINTS, ICON_DISC_FILES, icon_iso, repository_root, synthetic_ciso,
        synthetic_iso,
    };
    use gdl_media::{DiscEntryKind, GameCubeImage, MAX_DISC_ENTRIES, Sha256Digest};
    use serde_json::{Value, json};

    use super::{
        COMMITTED, DiscTrust, DiscTrustError, GAMECUBE_FINGERPRINTS_FORMAT,
        GAMECUBE_FINGERPRINTS_VERSION, MAX_FINGERPRINT_SETS,
    };
    use crate::install::InstallError;
    use crate::install::tests::{PLAYERS_DISC_FILES, RemovedAfter, players_disc, remove_folder};

    /// The fingerprint writer's output for the icon disc's tree, which the reader is held to.
    const WRITER_GOLDEN: &str = include_str!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../../../tests/scripts/data/launcher/gamecube-fingerprints.json"
    ));

    /// The most bytes a refusal may take, so that returning one by value stays cheap.
    const MOST_ERROR_BYTES: usize = 128;

    /// The files the tests' discs hold, each by its disc path: the files the game cannot start
    /// without, as the USA disc spells them.
    const TEST_DISC_PATHS: [&str; 3] = [
        "Gauntlet/PDATA/WAR.WAD",
        "Gauntlet/WDATA/TOWER.WAD",
        "carddemo/icon.tpl",
    ];

    /// Where in the repository the player's disc's files are copied to be fingerprinted, and
    /// taken away once they are.
    const PLAYERS_COPY: &str = "build/launcher-disc-fingerprints";

    /// The most paths a failure of the player's disc names for each set.
    const MOST_NAMED: usize = 8;

    /// The trust the image `disc` gives, read as [`DiscTrust::of_image`] reads the disc a test
    /// installs, from a file of the image's bytes.
    fn trust_of(disc: &[u8]) -> DiscTrust {
        let folder = tempfile::tempdir().unwrap();
        let path = folder.path().join("game.iso");
        fs::write(&path, disc).unwrap();
        let mut image = GameCubeImage::open(&path).unwrap();
        let trust = DiscTrust::of_image(&mut image);
        drop(image);
        trust
    }

    /// The one table of `trust`, which a test's disc gives.
    fn only_set(trust: &DiscTrust) -> &DigestTable {
        assert_eq!(trust.sets.len(), 1);
        &trust.sets[0]
    }

    /// The fixtures' fingerprints, read as JSON, to be changed.
    fn written() -> Value {
        serde_json::from_str(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap()
    }

    /// What `document`, written out, is refused by.
    fn refused(document: &Value) -> DiscTrustError {
        DiscTrust::parse(&document.to_string()).unwrap_err()
    }

    #[test]
    fn the_image_gives_the_files_an_install_copies() {
        // The icon disc's set holds a digest for each of its files, those the install lists as it
        // copies them, and none for its folders.
        let icon = trust_of(&icon_iso());
        let table = only_set(&icon);
        let listed: Value = serde_json::from_str(ICON_DISC_FILES).unwrap();
        let files = listed["files"].as_array().unwrap();
        assert_eq!(table.len(), files.len());
        for file in files {
            let path = file["path"].as_str().unwrap();
            let digest = table.get(path).map(|digest| digest.hex());
            assert_eq!(digest.as_deref(), file["sha256"].as_str(), "{path}");
        }
        for folder in listed["folders"].as_array().unwrap() {
            assert_eq!(table.get(folder.as_str().unwrap()), None, "{folder}");
        }
        // Each file is kept under its path as the disc spells it, letter case included.
        assert_eq!(table.get("gauntlet/pdata/war.wad"), None);
        let keys: Vec<Sha256Digest> = table.keys().copied().collect();
        let mut paths: Vec<Sha256Digest> = TEST_DISC_PATHS
            .iter()
            .map(|path| DigestTable::path_key(path))
            .collect();
        paths.sort_unstable();
        assert_eq!(keys, paths);

        // The disc's container does not matter: an ISO and its sparse CISO give one set.
        let iso = synthetic_iso();
        let plain = trust_of(&iso);
        assert_eq!(trust_of(&synthetic_ciso(&iso)), plain);
        // The two discs differ in their icon alone.
        let changed: Vec<&str> = TEST_DISC_PATHS
            .into_iter()
            .filter(|path| only_set(&plain).get(path) != table.get(path))
            .collect();
        assert_eq!(changed, ["carddemo/icon.tpl"]);
    }

    #[test]
    fn the_fixtures_set_is_the_fixtures_discs() {
        let fixtures = DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap();
        // The fixtures' two sets are the synthetic disc's and the icon disc's, in that order, as
        // the launcher's own reader of the discs gives them.
        let discs = [synthetic_iso(), icon_iso()];
        let read: Vec<DigestTable> = discs
            .iter()
            .map(|disc| only_set(&trust_of(disc)).clone())
            .collect();
        assert_eq!(*fixtures.sets, *read);
        assert_ne!(fixtures.sets[0], fixtures.sets[1]);
        // The text holds digests and the disc's identity alone: no path, no name and no size.
        for word in [
            "Gauntlet", "carddemo", "WAR.WAD", "icon.tpl", "\"size\"", "\"path\"",
        ] {
            assert!(
                !GAMECUBE_FIXTURE_FINGERPRINTS.contains(word),
                "the fixtures' fingerprints hold {word}"
            );
        }
    }

    #[test]
    fn the_python_golden_parses_to_the_same_tables() {
        // The writer's fingerprints of the icon disc's tree read as one set: the icon disc's, as
        // the launcher reads the disc, and the fixtures' second.
        let golden = DiscTrust::parse(WRITER_GOLDEN).unwrap();
        let icon = trust_of(&icon_iso());
        assert_eq!(golden, icon);
        let fixtures = DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap();
        assert_eq!(*only_set(&golden), fixtures.sets[1]);
        // Its rows are written in the order of their path digests, as the table keeps them.
        let document: Value = serde_json::from_str(WRITER_GOLDEN).unwrap();
        let rows: Vec<(String, String)> = document["sets"][0]["files"]
            .as_array()
            .unwrap()
            .iter()
            .map(|row| {
                let text = |key: &str| row[key].as_str().unwrap().to_owned();
                (text("pathSha256"), text("sha256"))
            })
            .collect();
        let kept: Vec<(String, String)> = only_set(&golden)
            .iter()
            .map(|(key, digest)| (key.hex(), digest.hex()))
            .collect();
        assert_eq!(rows, kept);
    }

    #[test]
    fn the_committed_sets_parse() {
        let committed = DiscTrust::committed();
        assert_eq!(DiscTrust::parse(COMMITTED).unwrap(), committed);
        // The file is read once, and its sets shared by every trust it gives.
        assert!(Arc::ptr_eq(&committed.sets, &DiscTrust::committed().sets));
        // One set, taken from the trusted machine's disc: a fingerprint for each file the disc
        // keeps, those the game cannot start without among them, each under its path as the disc
        // spells it.
        let set = only_set(&committed);
        assert_eq!(set.len(), PLAYERS_DISC_FILES);
        for path in TEST_DISC_PATHS {
            assert!(set.get(path).is_some(), "{path}");
        }
        assert!(set.get("gauntlet/pdata/war.wad").is_none());
        // Its rows are written in the order of their path digests, as the table keeps them, and
        // the file as the writer renders it: in ASCII, with LF line ends and a final newline.
        let document: Value = serde_json::from_str(COMMITTED).unwrap();
        let rows: Vec<String> = document["sets"][0]["files"]
            .as_array()
            .unwrap()
            .iter()
            .map(|row| row["pathSha256"].as_str().unwrap().to_owned())
            .collect();
        let kept: Vec<String> = set.keys().map(|key| key.hex()).collect();
        assert_eq!(rows, kept);
        assert!(COMMITTED.is_ascii());
        assert!(COMMITTED.ends_with('\n') && !COMMITTED.contains('\r'));
        // The file holds digests and the disc's identity alone: no path, no name and no size.
        for word in [
            "Gauntlet", "carddemo", "WAR.WAD", "icon.tpl", "\"size\"", "\"path\"", "\"name\"",
        ] {
            assert!(!COMMITTED.contains(word), "the fingerprints hold {word}");
        }
    }

    #[test]
    fn the_shipped_sets_are_the_committed_ones_or_with_the_hooks_the_fixtures() {
        let shipped = DiscTrust::shipped();
        #[cfg(feature = "test-hooks")]
        assert_eq!(
            shipped,
            DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap()
        );
        #[cfg(not(feature = "test-hooks"))]
        assert_eq!(shipped, DiscTrust::committed());
    }

    /// The fingerprint rule `error` refuses a disc by, and the path or path digest it names.
    fn refusal(error: InstallError) -> (FingerprintRule, String) {
        match error {
            InstallError::Fingerprint { path, rule } => (rule, path.into()),
            error => panic!("{error:?}"),
        }
    }

    /// A trust of one set for each of `sets`, each a list of a file's disc path beside its bytes.
    fn trust_of_sets(sets: &[&[(&str, &[u8])]]) -> DiscTrust {
        let mut document = written();
        let written_sets: Vec<Value> = sets
            .iter()
            .map(|files| {
                let rows: Vec<Value> = files
                    .iter()
                    .map(|(path, bytes)| {
                        json!({
                            "pathSha256": DigestTable::path_key(path).hex(),
                            "sha256": Sha256Digest::of(bytes).hex(),
                        })
                    })
                    .collect();
                json!({"revision": 1, "files": rows})
            })
            .collect();
        document["sets"] = Value::Array(written_sets);
        DiscTrust::parse(&document.to_string()).unwrap()
    }

    #[test]
    fn a_disc_keeps_the_sets_of_its_names_while_its_files_match_them() {
        // The fixtures' two sets name the same files, which differ in the icon alone, so a disc
        // of those files matches both until its icon is copied.
        let trust = DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap();
        let synthetic = only_set(&trust_of(&synthetic_iso())).clone();
        let icon = only_set(&trust_of(&icon_iso())).clone();
        let digest = |table: &DigestTable, path: &str| table.get(path).unwrap();
        for (disc, other) in [(&synthetic, &icon), (&icon, &synthetic)] {
            let mut candidates = trust.candidates(TEST_DISC_PATHS).unwrap();
            assert_eq!(candidates.sets, [0, 1]);
            for path in TEST_DISC_PATHS[..2].iter().copied() {
                candidates.hold(&trust, path, digest(disc, path)).unwrap();
                assert_eq!(candidates.sets, [0, 1], "{path}");
            }
            candidates
                .hold(&trust, TEST_DISC_PATHS[2], digest(disc, TEST_DISC_PATHS[2]))
                .unwrap();
            let kept = usize::from(*disc == icon);
            assert_eq!(candidates.sets, [kept]);
            // The other disc's icon is no longer one the disc may have.
            let refused = candidates
                .hold(
                    &trust,
                    TEST_DISC_PATHS[2],
                    digest(other, TEST_DISC_PATHS[2]),
                )
                .unwrap_err();
            assert_eq!(
                refusal(refused),
                (FingerprintRule::Digest, TEST_DISC_PATHS[2].to_owned())
            );
            assert!(candidates.sets.is_empty());
        }
        // Bytes of no set are refused at once, naming the file, and a file of no set too.
        let mut candidates = trust.candidates(TEST_DISC_PATHS).unwrap();
        let refused = candidates
            .hold(&trust, TEST_DISC_PATHS[0], Sha256Digest::of(b"other bytes"))
            .unwrap_err();
        assert_eq!(
            refusal(refused),
            (FingerprintRule::Digest, TEST_DISC_PATHS[0].to_owned())
        );
        let mut candidates = trust.candidates(TEST_DISC_PATHS).unwrap();
        let refused = candidates
            .hold(
                &trust,
                "carddemo/other.tpl",
                digest(&icon, TEST_DISC_PATHS[2]),
            )
            .unwrap_err();
        assert_eq!(
            refusal(refused).0,
            FingerprintRule::Digest,
            "a file the disc's names left out"
        );
        // The order the disc lists its files in does not matter.
        let mut reversed = TEST_DISC_PATHS;
        reversed.reverse();
        assert_eq!(trust.candidates(reversed).unwrap().sets, [0, 1]);
    }

    #[test]
    fn a_disc_of_other_names_is_refused_by_the_first_name_it_breaks() {
        let trust = DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap();
        // A file of no set is named, the first in the disc's order, before anything else: here
        // the one that comes last by its letters and by its path's digest.
        let extra = [
            TEST_DISC_PATHS[0],
            "carddemo/extra.tpl",
            TEST_DISC_PATHS[1],
            "Gauntlet/PDATA/NONE.WAD",
            TEST_DISC_PATHS[2],
        ];
        assert!(extra[1] > extra[3]);
        assert!(DigestTable::path_key(extra[1]) > DigestTable::path_key(extra[3]));
        assert_eq!(
            refusal(trust.candidates(extra).unwrap_err()),
            (FingerprintRule::Missing, "carddemo/extra.tpl".to_owned())
        );
        // A path differs in its letter case as the disc spells it.
        let cased = [
            "gauntlet/pdata/war.wad",
            TEST_DISC_PATHS[1],
            TEST_DISC_PATHS[2],
        ];
        assert_eq!(
            refusal(trust.candidates(cased).unwrap_err()),
            (FingerprintRule::Missing, cased[0].to_owned())
        );
        // A file the sets hold that the disc lacks is named by its path digest.
        for lacked in TEST_DISC_PATHS {
            let kept = TEST_DISC_PATHS.into_iter().filter(|path| *path != lacked);
            assert_eq!(
                refusal(trust.candidates(kept).unwrap_err()),
                (
                    FingerprintRule::Unexpected,
                    DigestTable::path_key(lacked).hex()
                ),
                "{lacked}"
            );
        }
        // A disc of no files lacks the first file of the first set, by its digest's order.
        let first = *trust.sets[0].keys().next().unwrap();
        assert_eq!(
            refusal(trust.candidates([]).unwrap_err()),
            (FingerprintRule::Unexpected, first.hex())
        );
        // Every file is some set's and every set's files are the disc's, but no set holds them
        // all: the first set is told by the first of the disc's files it lacks.
        let halves = trust_of_sets(&[
            &[("Gauntlet/A.WAD", &b"a"[..])],
            &[("Gauntlet/B.WAD", &b"b"[..])],
        ]);
        let both = ["Gauntlet/A.WAD", "Gauntlet/B.WAD"];
        assert_eq!(
            refusal(halves.candidates(both).unwrap_err()),
            (FingerprintRule::Missing, "Gauntlet/B.WAD".to_owned())
        );
        assert_eq!(halves.candidates(["Gauntlet/B.WAD"]).unwrap().sets, [1]);
    }

    #[test]
    #[ignore = "needs the player's disc image"]
    fn the_committed_set_is_the_players_disc() {
        // The player's disc's kept files, copied as an install copies them into a folder of the
        // repository's build folder, match exactly one committed set: the digests the copy
        // returns, which an install holds the disc to, each under its path as the disc spells it.
        // The folder is taken away afterwards, as it is first when an earlier run left it. A
        // failure names paths and counts, never what a file holds.
        let destination = repository_root().join(PLAYERS_COPY);
        remove_folder(&destination);
        let removed = RemovedAfter(destination.clone());
        let mut image = players_disc();
        let revision = image.revision();
        fs::create_dir_all(&destination)
            .unwrap_or_else(|error| panic!("{}: {}", destination.display(), error.kind()));
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let entries = image.entries().to_vec();
        let mut copied = BTreeMap::new();
        for entry in &entries {
            let path = entry.path.as_str();
            let place = entry.path.path_under(&destination);
            let DiscEntryKind::File { size, .. } = entry.kind else {
                fs::create_dir(&place).unwrap_or_else(|error| panic!("{path}: {}", error.kind()));
                continue;
            };
            let mut file =
                fs::File::create(&place).unwrap_or_else(|error| panic!("{path}: {}", error.kind()));
            let digest = image
                .copy(entry, &mut file, &job)
                .unwrap_or_else(|error| panic!("{path}: {}", error.rule()));
            drop(file);
            let written = fs::metadata(&place)
                .unwrap_or_else(|error| panic!("{path}: {}", error.kind()))
                .len();
            assert_eq!(written, size, "{path}");
            assert!(
                copied.insert(path.to_owned(), digest).is_none(),
                "{path}: a file listed twice"
            );
        }
        drop(image);
        assert_eq!(copied.len(), PLAYERS_DISC_FILES);
        let rows: Vec<FingerprintRow> = copied
            .iter()
            .map(|(path, digest)| FingerprintRow {
                path_sha256: DigestTable::path_key(path).hex(),
                sha256: digest.hex(),
            })
            .collect();
        let read = DigestTable::from_rows(&rows, MAX_DISC_ENTRIES)
            .expect("a disc's files are within a set's bounds and each has a path of its own");
        let committed = DiscTrust::committed();
        let matching = committed.sets.iter().filter(|set| **set == read).count();
        assert_eq!(
            matching,
            1,
            "the disc's {} files match {matching} committed sets: {}",
            copied.len(),
            differences(&committed, &copied, &read)
        );
        // The set is labelled with the revision of the disc it was taken from.
        let index = committed
            .sets
            .iter()
            .position(|set| *set == read)
            .expect("the matching set");
        let document: Value = serde_json::from_str(COMMITTED).unwrap();
        assert_eq!(document["sets"][index]["revision"], json!(revision));

        remove_folder(&destination);
        drop(removed);
        assert!(fs::symlink_metadata(&destination).is_err());
    }

    /// How each set of `trust` differs from the player's disc, whose files `copied` holds by their
    /// paths and `read` by their path digests, each with its digest: how many of the disc's files
    /// the set holds another digest of or none, the first [`MOST_NAMED`] of them by path, and how
    /// many of the set's fingerprints are of no file of the disc.
    fn differences(
        trust: &DiscTrust,
        copied: &BTreeMap<String, Sha256Digest>,
        read: &DigestTable,
    ) -> String {
        let on_the_disc: BTreeSet<&Sha256Digest> = read.keys().collect();
        let told: Vec<String> = trust
            .sets
            .iter()
            .enumerate()
            .map(|(index, set)| {
                let differing: Vec<&str> = copied
                    .iter()
                    .filter(|(path, digest)| set.get(path) != Some(**digest))
                    .map(|(path, _)| path.as_str())
                    .collect();
                let lacked = set.keys().filter(|key| !on_the_disc.contains(key)).count();
                format!(
                    "set {index}: {} of the disc's files differ or are not held {:?}, {lacked} of \
                     its fingerprints are of no file of the disc",
                    differing.len(),
                    &differing[..differing.len().min(MOST_NAMED)]
                )
            })
            .collect();
        told.join("; ")
    }

    #[test]
    fn the_parser_refuses_each_rule() {
        let golden = written();
        let parsed = DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap();
        assert_eq!(parsed.sets.len(), 2);
        assert_eq!(golden["format"], GAMECUBE_FINGERPRINTS_FORMAT);
        assert_eq!(golden["version"], GAMECUBE_FINGERPRINTS_VERSION);

        // Keys the reader does not know are passed over, at the top, in a set and in a row.
        let mut annotated = golden.clone();
        annotated["comment"] = json!("taken on the trusted machine");
        annotated["sets"][0]["comment"] = json!("a pressing");
        annotated["sets"][1]["files"][0]["comment"] = json!("a row");
        assert_eq!(DiscTrust::parse(&annotated.to_string()).unwrap(), parsed);
        // A set of the other revision the game was pressed as is a disc's too, and one path may
        // be fingerprinted in every set.
        let mut revisions = golden.clone();
        revisions["sets"][0]["revision"] = json!(0);
        assert_eq!(DiscTrust::parse(&revisions.to_string()).unwrap(), parsed);

        // What is not JSON of the writer's shape.
        for text in ["", "fingerprints", "[]", "{}"] {
            let error = DiscTrust::parse(text).unwrap_err();
            assert!(matches!(error, DiscTrustError::Json { .. }), "{text:?}");
        }
        let mut shapes = Vec::new();
        for key in ["format", "version", "gameId", "discNumber", "sets"] {
            let mut without = golden.clone();
            without.as_object_mut().unwrap().remove(key);
            shapes.push(without);
        }
        for key in ["revision", "files"] {
            let mut without = golden.clone();
            without["sets"][1].as_object_mut().unwrap().remove(key);
            shapes.push(without);
        }
        for (pointer, value) in [
            ("/version", json!("1")),
            ("/discNumber", json!("0")),
            ("/gameId", json!(0)),
            ("/sets", json!({})),
            ("/sets/0/revision", json!("1")),
            ("/sets/0/revision", json!(-1)),
            ("/sets/1/files/2/sha256", json!(null)),
        ] {
            let mut other = golden.clone();
            *other.pointer_mut(pointer).unwrap() = value;
            shapes.push(other);
        }
        for shape in &shapes {
            assert!(
                matches!(refused(shape), DiscTrustError::Json { .. }),
                "{shape}"
            );
        }

        // Another format, or another version of it.
        let mut other = golden.clone();
        other["format"] = json!("gdl-legends-fingerprints");
        assert!(matches!(refused(&other), DiscTrustError::Format));
        let mut other = golden.clone();
        other["version"] = json!(2);
        assert!(matches!(refused(&other), DiscTrustError::Version));

        // Another game ID, written another way, another disc number, or a set of a revision the
        // game was never pressed as.
        for (pointer, value) in [
            ("/gameId", json!("GUNP5D")),
            ("/gameId", json!("gune5d")),
            ("/gameId", json!("GUNE5D ")),
            ("/discNumber", json!(1)),
            ("/sets/1/revision", json!(2)),
        ] {
            let mut other = golden.clone();
            *other.pointer_mut(pointer).unwrap() = value;
            assert!(
                matches!(refused(&other), DiscTrustError::Identity),
                "{pointer} {}",
                other.pointer(pointer).unwrap()
            );
        }

        // More sets than a file may hold, refused before any row is looked at.
        let mut crowded = golden.clone();
        let mut sets = vec![golden["sets"][0].clone(); MAX_FINGERPRINT_SETS + 1];
        sets[0]["files"][0]["sha256"] = json!("");
        crowded["sets"] = Value::Array(sets.clone());
        assert!(matches!(refused(&crowded), DiscTrustError::TooMany));
        // As many as it may hold are read.
        sets.truncate(MAX_FINGERPRINT_SETS);
        sets[0] = golden["sets"][0].clone();
        crowded["sets"] = Value::Array(sets);
        let most = DiscTrust::parse(&crowded.to_string()).unwrap();
        assert_eq!(most.sets.len(), MAX_FINGERPRINT_SETS);

        // A digest that is not 64 lowercase hexadecimal digits, in either place of a row, named by
        // its set and its row.
        let first = golden["sets"][1]["files"][0]["pathSha256"]
            .as_str()
            .unwrap()
            .to_owned();
        let third = golden["sets"][1]["files"][2]["sha256"]
            .as_str()
            .unwrap()
            .to_owned();
        for (set, row, key, value) in [
            (1, 2, "sha256", third.to_uppercase()),
            (1, 0, "pathSha256", first[..63].to_owned()),
            (0, 1, "sha256", String::new()),
        ] {
            let mut other = golden.clone();
            other["sets"][set]["files"][row][key] = json!(value);
            match refused(&other) {
                DiscTrustError::Digest {
                    set: refused_set,
                    row: refused_row,
                } => assert_eq!((refused_set, refused_row), (set, row), "{key}"),
                error => panic!("{set} {row} {key}: {error:?}"),
            }
        }

        // Two fingerprints of one set under one key.
        let mut twice = golden.clone();
        twice["sets"][1]["files"][1]["pathSha256"] = json!(first);
        match refused(&twice) {
            DiscTrustError::Duplicate { set, key } => {
                assert_eq!(set, 1);
                assert_eq!(&*key, first);
            }
            error => panic!("{error:?}"),
        }

        // No set, or a set without a fingerprint.
        let mut no_sets = golden.clone();
        no_sets["sets"] = json!([]);
        assert!(matches!(refused(&no_sets), DiscTrustError::Empty));
        let mut no_files = golden.clone();
        no_files["sets"][1]["files"] = json!([]);
        assert!(matches!(refused(&no_files), DiscTrustError::Empty));

        // More rows in a set than a disc's trees may hold, refused before any of its rows is
        // looked at. The rows are written into the text as text, which keeps the test's memory to
        // the text's.
        let mut long = golden;
        long["sets"][1]["files"] = json!([]);
        let without_rows = long.to_string();
        let rows = vec![r#"{"pathSha256":"","sha256":""}"#; MAX_DISC_ENTRIES + 1].join(",");
        let text = without_rows.replacen(r#""files":[]"#, &format!(r#""files":[{rows}]"#), 1);
        assert_ne!(text, without_rows);
        let error = DiscTrust::parse(&text).unwrap_err();
        assert!(matches!(error, DiscTrustError::TooMany), "{error:?}");
        // As many rows as the bound, each its own path, are a set.
        let digest = "0".repeat(64);
        let rows: Vec<String> = (0..MAX_DISC_ENTRIES)
            .map(|at| {
                let path = DigestTable::path_key(&at.to_string()).hex();
                format!(r#"{{"pathSha256":"{path}","sha256":"{digest}"}}"#)
            })
            .collect();
        let rows = rows.join(",");
        let text = without_rows.replacen(r#""files":[]"#, &format!(r#""files":[{rows}]"#), 1);
        let most = DiscTrust::parse(&text).unwrap();
        assert_eq!(most.sets[1].len(), MAX_DISC_ENTRIES);
    }

    #[test]
    fn every_refusal_names_its_rule_and_stays_small() {
        let refusals = [
            (
                DiscTrustError::Json {
                    detail: "expected value".into(),
                },
                "json",
            ),
            (DiscTrustError::Format, "format"),
            (DiscTrustError::Version, "version"),
            (DiscTrustError::Identity, "identity"),
            (DiscTrustError::TooMany, "tooMany"),
            (DiscTrustError::Digest { set: 1, row: 2 }, "digest"),
            (
                DiscTrustError::Duplicate {
                    set: 0,
                    key: "00".repeat(32).into(),
                },
                "duplicate",
            ),
            (DiscTrustError::Empty, "empty"),
        ];
        for (error, rule) in &refusals {
            assert_eq!(error.rule(), *rule, "{error}");
            assert!(!error.to_string().is_empty(), "{rule}");
        }
        assert!(size_of::<DiscTrustError>() <= MOST_ERROR_BYTES);
        // Too many is told by this reader's own bounds, never by those of the Dreamcast disc's
        // table the rows are kept in.
        let told = DiscTrustError::TooMany.to_string();
        assert!(told.contains(&MAX_FINGERPRINT_SETS.to_string()), "{told}");
        assert!(told.contains(&MAX_DISC_ENTRIES.to_string()), "{told}");
        assert!(
            !told.contains(&gdl_extract::MAX_FINGERPRINTS.to_string()),
            "{told}"
        );
        // A table's refusal of its rows becomes the set's.
        assert!(matches!(
            DiscTrustError::of_rows(3, FingerprintsError::Digest { row: 7 }),
            DiscTrustError::Digest { set: 3, row: 7 }
        ));
        assert!(matches!(
            DiscTrustError::of_rows(2, FingerprintsError::TooMany { most: 4 }),
            DiscTrustError::TooMany
        ));
        match DiscTrustError::of_rows(
            1,
            FingerprintsError::Duplicate {
                key: "ab".repeat(32).into(),
            },
        ) {
            DiscTrustError::Duplicate { set, key } => {
                assert_eq!(set, 1);
                assert_eq!(&*key, "ab".repeat(32));
            }
            error => panic!("{error:?}"),
        }
    }
}
