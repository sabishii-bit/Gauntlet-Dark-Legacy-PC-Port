//! The Legends expansions' trees: extraction from the N64 and Dreamcast dumps, byte for byte as
//! the Python extractors write them, held as the scripts hold a dump or as an installation does,
//! the fingerprints that identify a dump's files, and the check of an extracted tree against its
//! manifests and those fingerprints.
#![forbid(unsafe_code)]

mod dreamcast;
mod error;
mod fingerprints;
mod n64;
mod pyjson;
mod strictness;
mod tree;
#[cfg(test)]
mod vectors;
mod verify;

use gdl_files::{BLOCK_LEN, PhaseId};
use gdl_media::{Console, OverlayTable, ROMDISK_LIMITS, RomdiskLimits, US_OVERLAYS};

pub use dreamcast::{
    CheckedDisc, DISC_FOLDER, DISC_FORMAT, DISC_MANIFEST, DISC_SCOPE, DISK_ROM, DiscFileRow,
    DiscManifest, DreamcastExtraction, ExternalRow, IP_BIN, NATIVE_BLOCK_LEN, NATIVE_FOLDER,
    NATIVE_FORMAT, NATIVE_MANIFEST, NATIVE_SCOPE, NativeFileRow, NativeManifest, SIZES_ROM,
    check_dreamcast, extract_dreamcast, measure_dreamcast,
};
pub use error::{ExtractError, FingerprintRule, NativeRule, TreeRule};
pub use fingerprints::{
    FINGERPRINTS_FORMAT, FINGERPRINTS_VERSION, Fingerprints, FingerprintsError, MAX_FINGERPRINTS,
};
pub use n64::{
    CheckedRom, MAP_OBJECTS, MAP_PREFIX, MAP_WORLD_SUFFIX, MapRow, N64_FORMAT, N64_MANIFEST,
    N64_VERSION, N64Extraction, N64FileRow, N64Manifest, N64Source, ProgramRow, WAD_SUFFIX,
    check_n64, extract_n64,
};
pub use pyjson::{INDENT, JsonValue, render};
pub use strictness::{Strictness, Trust};
pub use verify::{
    Damage, DamageKind, MAX_TREE_ENTRIES, MAX_TREE_NAME_BYTES, VerifyError, VerifyLevel,
    VerifyReport, verify_tree,
};

use verify::TreeBounds;

/// An expansion the launcher installs from the player's own dump, named as its folder in an
/// installation is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Expansion {
    /// The N64 Legends expansion, extracted from the cartridge's ROM.
    N64,
    /// The Dreamcast Legends expansion, extracted from the GD-ROM.
    Dreamcast,
}

impl Expansion {
    /// Every expansion.
    pub const ALL: [Expansion; 2] = [Expansion::N64, Expansion::Dreamcast];

    /// The expansion `word` names exactly, as [`as_str`](Expansion::as_str) gives its name.
    pub fn parse(word: &str) -> Option<Expansion> {
        Expansion::ALL
            .into_iter()
            .find(|expansion| expansion.as_str() == word)
    }

    /// The expansion's stable machine name, which is also its folder's name in an installation.
    pub fn as_str(self) -> &'static str {
        match self {
            Expansion::N64 => "n64",
            Expansion::Dreamcast => "dreamcast",
        }
    }

    /// The console whose dump the expansion is extracted from.
    pub fn console(self) -> Console {
        match self {
            Expansion::N64 => Console::Nintendo64,
            Expansion::Dreamcast => Console::Dreamcast,
        }
    }

    /// The manifests the expansion's tree holds at its top, in the order the extraction writes
    /// them: [`N64_MANIFEST`] for N64; [`DISC_MANIFEST`] and [`NATIVE_MANIFEST`] for Dreamcast.
    pub fn manifests(self) -> &'static [&'static str] {
        match self {
            Expansion::N64 => &[N64_MANIFEST],
            Expansion::Dreamcast => &[DISC_MANIFEST, NATIVE_MANIFEST],
        }
    }
}

/// The phase of an N64 extraction that reads the ROM's files and decides on them, before anything
/// is written.
pub const READ_CARTRIDGE: PhaseId = PhaseId("readCartridge");

/// The phase of a Dreamcast extraction that reads the disc and decides on it, before anything is
/// written.
pub const READ_DISC: PhaseId = PhaseId("readDisc");

/// The phase of an extraction that writes the tree's files into the staging.
pub const UNPACK: PhaseId = PhaseId("unpack");

/// The last phase of an extraction, which writes the manifest the tree is checked against once
/// every file it records is in the staging.
pub const CHECK: PhaseId = PhaseId("check");

/// What an extraction and a check of a tree are held to and how they work: the bounds of the
/// ROMDISK, the boot table the overlays are read through, the most bytes written or read between
/// two looks at the job's cancel, and how far a check's walk of a tree may go.
#[derive(Clone, Copy, Debug)]
pub(crate) struct ExtractSettings {
    /// The most files a ROMDISK may list, and the most they may expand to.
    pub(crate) romdisk_limits: RomdiskLimits,
    /// Where the ROM keeps its table of executable overlays, for the ROM it is known for.
    pub(crate) overlays: OverlayTable,
    /// The most bytes a file is written in, or read in, between two looks at the job's cancel.
    pub(crate) block_len: usize,
    /// How far a check's walk of a tree may go before it refuses the tree as too large.
    pub(crate) tree_bounds: TreeBounds,
}

impl ExtractSettings {
    /// What a player's extraction is held to: the N64 extractor's limits, the US ROM's boot table,
    /// the blocks every long file operation works in, and the bounds of a tree's walk.
    pub(crate) const SHIPPED: ExtractSettings = ExtractSettings {
        romdisk_limits: ROMDISK_LIMITS,
        overlays: US_OVERLAYS,
        block_len: BLOCK_LEN,
        tree_bounds: TreeBounds {
            entries: MAX_TREE_ENTRIES,
            name_bytes: MAX_TREE_NAME_BYTES,
        },
    };
}

#[cfg(test)]
mod tests {
    use gdl_files::BLOCK_LEN;
    use gdl_media::{Console, ROMDISK_LIMITS, US_OVERLAYS};

    use super::{
        CHECK, Expansion, ExtractSettings, MAX_TREE_ENTRIES, MAX_TREE_NAME_BYTES, READ_CARTRIDGE,
        READ_DISC, TreeBounds, UNPACK,
    };
    use crate::vectors::{Listed, dreamcast_vectors, listed, n64_vectors};

    #[test]
    fn expansions_are_named_as_their_folders() {
        assert_eq!(Expansion::ALL.map(Expansion::as_str), ["n64", "dreamcast"]);
        for expansion in Expansion::ALL {
            assert_eq!(Expansion::parse(expansion.as_str()), Some(expansion));
            // The console's machine name is the expansion's.
            assert_eq!(expansion.console().as_str(), expansion.as_str());
        }
        assert_eq!(Expansion::N64.console(), Console::Nintendo64);
        assert_eq!(Expansion::Dreamcast.console(), Console::Dreamcast);
        // Only the exact names are read.
        for word in [
            "",
            "N64",
            "Dreamcast",
            "n64 ",
            " dreamcast",
            "gamecube",
            "dc",
        ] {
            assert_eq!(Expansion::parse(word), None, "{word:?}");
        }
    }

    #[test]
    fn each_expansion_names_its_manifests() {
        assert_eq!(Expansion::N64.manifests(), ["manifest.json"]);
        assert_eq!(
            Expansion::Dreamcast.manifests(),
            ["disc-manifest.json", "native-manifest.json"]
        );
        // They are the JSON files at the top of every tree the vectors record of the expansion,
        // and there are no others: the files the extractor writes for the tree to be checked by.
        let n64 = n64_vectors();
        let dreamcast = dreamcast_vectors();
        let n64_trees = n64["trees"].as_object().expect("the N64 trees").values();
        let n64_trees = n64_trees.map(|tree| (Expansion::N64, listed(tree)));
        let full = listed(&dreamcast["sets"]["full"]["tree"]);
        let trees: Vec<(Expansion, Vec<Listed>)> =
            n64_trees.chain([(Expansion::Dreamcast, full)]).collect();
        assert!(trees.len() > 2, "{} trees", trees.len());
        for (expansion, tree) in trees {
            let mut at_top: Vec<&str> = tree
                .iter()
                .map(|(path, _, _)| path.as_str())
                .filter(|path| !path.contains('/') && path.ends_with(".json"))
                .collect();
            at_top.sort_unstable();
            let mut named = expansion.manifests().to_vec();
            named.sort_unstable();
            assert_eq!(at_top, named, "{}", expansion.as_str());
        }
    }

    #[test]
    fn a_players_extraction_is_held_to_the_extractors_bounds() {
        let shipped = ExtractSettings::SHIPPED;
        assert_eq!(shipped.romdisk_limits, ROMDISK_LIMITS);
        assert_eq!(shipped.overlays, US_OVERLAYS);
        assert_eq!(shipped.block_len, BLOCK_LEN);
        // A check walks a tree no further than the crate's public bounds, far above the largest
        // tree an extraction writes.
        let bounds = TreeBounds {
            entries: MAX_TREE_ENTRIES,
            name_bytes: MAX_TREE_NAME_BYTES,
        };
        assert_eq!(shipped.tree_bounds, bounds);
        assert_eq!((MAX_TREE_ENTRIES, MAX_TREE_NAME_BYTES), (200_000, 16 << 20));
        // The phases' names, as a job's progress shows them.
        let phases = [READ_CARTRIDGE, READ_DISC, UNPACK, CHECK].map(|phase| phase.0);
        assert_eq!(phases, ["readCartridge", "readDisc", "unpack", "check"]);
    }
}
