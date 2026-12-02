//! The names the launcher gives what it owns of an expansion: under the expansion's folder in an
//! installation, and in the state folder for the changes it makes there, each spelt once.

use gdl_extract::Expansion;

/// The folder of an expansion's tree while it is on, under the expansion's folder in an
/// installation: where the game looks for the expansion's maps.
pub const EXTRACTED: &str = "extracted";

/// The same folder while the expansion is off: a name the game's search never looks under, so the
/// game passes the tree by without its being moved anywhere else.
pub const EXTRACTED_OFF: &str = "extracted.off";

/// The expansion's receipt, beside its tree: what the launcher installed there, from which dump.
pub const EXPANSION_RECEIPT: &str = "expansion.json";

/// Every name the launcher owns under an expansion's folder, in the order every list of them
/// keeps. Every other name there is the player's or another program's, which the launcher leaves
/// as it is.
pub const OWNED_NAMES: [&str; 3] = [EXTRACTED, EXTRACTED_OFF, EXPANSION_RECEIPT];

/// The prefix of the folder in the state folder where a change to the N64 expansion makes what it
/// will publish, which a random part follows.
pub const N64_STAGING_PREFIX: &str = "stage-n64-";

/// The prefix of the folder in the state folder where a change to the Dreamcast expansion makes
/// what it will publish, which a random part follows.
pub const DREAMCAST_STAGING_PREFIX: &str = "stage-dreamcast-";

/// The prefix of the folder in the state folder that a change to the N64 expansion moves the names
/// it replaces or removes into, which a random part follows.
pub const N64_RETIRED_PREFIX: &str = "retired-n64-";

/// The prefix of the folder in the state folder that a change to the Dreamcast expansion moves the
/// names it replaces or removes into, which a random part follows.
pub const DREAMCAST_RETIRED_PREFIX: &str = "retired-dreamcast-";

/// The journal of a change to the N64 expansion, in `.gdl-launcher/journal/`.
pub const N64_JOURNAL: &str = "expansion-n64.json";

/// The journal of a change to the Dreamcast expansion, in `.gdl-launcher/journal/`.
pub const DREAMCAST_JOURNAL: &str = "expansion-dreamcast.json";

/// The prefix of `expansion`'s stagings in the state folder.
pub fn staging_prefix(expansion: Expansion) -> &'static str {
    match expansion {
        Expansion::N64 => N64_STAGING_PREFIX,
        Expansion::Dreamcast => DREAMCAST_STAGING_PREFIX,
    }
}

/// The prefix of the folders in the state folder that `expansion`'s changes move names aside into.
pub fn retired_prefix(expansion: Expansion) -> &'static str {
    match expansion {
        Expansion::N64 => N64_RETIRED_PREFIX,
        Expansion::Dreamcast => DREAMCAST_RETIRED_PREFIX,
    }
}

/// The name of the journal of a change to `expansion`, in `.gdl-launcher/journal/`.
pub fn journal_name(expansion: Expansion) -> &'static str {
    match expansion {
        Expansion::N64 => N64_JOURNAL,
        Expansion::Dreamcast => DREAMCAST_JOURNAL,
    }
}

/// Which of an expansion's two tree folders: the one the game uses, or the one it passes by.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TreeName {
    /// [`EXTRACTED`]: the expansion is on.
    On,
    /// [`EXTRACTED_OFF`]: the expansion is off.
    Off,
}

impl TreeName {
    /// Both tree folders, the one that is on first, in the order of [`OWNED_NAMES`].
    pub const ALL: [TreeName; 2] = [TreeName::On, TreeName::Off];

    /// The tree folder `name` names, if it names one.
    pub(crate) fn named(name: &str) -> Option<TreeName> {
        TreeName::ALL.into_iter().find(|tree| tree.as_str() == name)
    }

    /// The folder's name under the expansion's folder.
    pub fn as_str(self) -> &'static str {
        match self {
            TreeName::On => EXTRACTED,
            TreeName::Off => EXTRACTED_OFF,
        }
    }

    /// The other of the two folders, the one a switch renames this one to.
    pub fn other(self) -> TreeName {
        match self {
            TreeName::On => TreeName::Off,
            TreeName::Off => TreeName::On,
        }
    }
}

#[cfg(test)]
mod tests {
    use gdl_extract::Expansion;
    use gdl_files::{Staging, is_staging_name};
    use gdl_release::Platform;

    use super::{
        DREAMCAST_JOURNAL, DREAMCAST_RETIRED_PREFIX, DREAMCAST_STAGING_PREFIX, EXPANSION_RECEIPT,
        EXTRACTED, EXTRACTED_OFF, N64_JOURNAL, N64_RETIRED_PREFIX, N64_STAGING_PREFIX, OWNED_NAMES,
        TreeName, journal_name, retired_prefix, staging_prefix,
    };
    use crate::catalog::levels_of;
    use crate::compat::{JOURNAL_NAMES, StateName, launcher_state_name};
    use crate::install::INSTALL_STAGING_PREFIX;
    use crate::update::{DOWNLOAD_PREFIX, UPDATE_STAGING_PREFIX, is_retired_launcher_name};

    #[test]
    fn the_names_are_the_launchers() {
        assert_eq!(EXTRACTED, "extracted");
        assert_eq!(EXTRACTED_OFF, "extracted.off");
        assert_eq!(EXPANSION_RECEIPT, "expansion.json");
        assert_eq!(
            OWNED_NAMES,
            ["extracted", "extracted.off", "expansion.json"]
        );
        assert_eq!(N64_STAGING_PREFIX, "stage-n64-");
        assert_eq!(DREAMCAST_STAGING_PREFIX, "stage-dreamcast-");
        assert_eq!(N64_RETIRED_PREFIX, "retired-n64-");
        assert_eq!(DREAMCAST_RETIRED_PREFIX, "retired-dreamcast-");
        assert_eq!(N64_JOURNAL, "expansion-n64.json");
        assert_eq!(DREAMCAST_JOURNAL, "expansion-dreamcast.json");
        // The journals are among those the state folder's rules know, after the install's and the
        // update's.
        assert_eq!(JOURNAL_NAMES[2..], [N64_JOURNAL, DREAMCAST_JOURNAL]);
    }

    #[test]
    fn each_prefix_makes_names_only_its_own_rule_takes() {
        let dest = tempfile::tempdir().unwrap();
        let others = [
            INSTALL_STAGING_PREFIX,
            UPDATE_STAGING_PREFIX,
            DOWNLOAD_PREFIX,
        ];
        let made = [
            (N64_STAGING_PREFIX, StateName::Staging),
            (DREAMCAST_STAGING_PREFIX, StateName::Staging),
            (N64_RETIRED_PREFIX, StateName::Retired),
            (DREAMCAST_RETIRED_PREFIX, StateName::Retired),
        ];
        for (prefix, kind) in made {
            // Each prefix passes the staging's rule for a prefix, so that a change makes its
            // folders as a staging is made, ...
            let staging = Staging::create_in(dest.path(), prefix)
                .unwrap_or_else(|error| panic!("{prefix}: {error}"));
            let name = staging.name();
            assert!(is_staging_name(prefix, name), "{name}");
            // ... the state folder's rules know what it holds, ...
            assert_eq!(launcher_state_name(name), Some(kind), "{name}");
            // ... and no other prefix's rule takes it, so that neither an install's nor an
            // update's sweep, nor another expansion's, ever takes it for its own.
            for other in others
                .into_iter()
                .chain(made.map(|(other, _)| other))
                .filter(|&other| other != prefix)
            {
                assert!(!is_staging_name(other, name), "{other} takes {name}");
            }
            for platform in Platform::ALL {
                assert!(!is_retired_launcher_name(name, platform), "{name}");
            }
        }
    }

    #[test]
    fn each_expansion_has_names_of_its_own() {
        for (expansion, staging, retired, journal) in [
            (
                Expansion::N64,
                N64_STAGING_PREFIX,
                N64_RETIRED_PREFIX,
                N64_JOURNAL,
            ),
            (
                Expansion::Dreamcast,
                DREAMCAST_STAGING_PREFIX,
                DREAMCAST_RETIRED_PREFIX,
                DREAMCAST_JOURNAL,
            ),
        ] {
            assert_eq!(staging_prefix(expansion), staging);
            assert_eq!(retired_prefix(expansion), retired);
            assert_eq!(journal_name(expansion), journal);
            // Each name says whose it is, by the expansion's own name.
            let own = expansion.as_str();
            assert_eq!(staging, format!("stage-{own}-"));
            assert_eq!(retired, format!("retired-{own}-"));
            assert_eq!(journal, format!("expansion-{own}.json"));
        }
    }

    #[test]
    fn the_trees_are_the_owned_names_before_the_receipt() {
        assert_eq!(TreeName::ALL, [TreeName::On, TreeName::Off]);
        assert_eq!(TreeName::ALL.map(TreeName::as_str), OWNED_NAMES[..2]);
        assert_eq!(OWNED_NAMES[2], EXPANSION_RECEIPT);
        for tree in TreeName::ALL {
            assert_eq!(TreeName::named(tree.as_str()), Some(tree));
        }
        for name in [EXPANSION_RECEIPT, "Extracted", "extracted.OFF", "", "n64"] {
            assert_eq!(TreeName::named(name), None, "{name}");
        }
    }

    #[test]
    fn the_game_searches_the_tree_that_is_on_alone() {
        assert_eq!(TreeName::On.as_str(), EXTRACTED);
        assert_eq!(TreeName::Off.as_str(), EXTRACTED_OFF);
        assert_eq!(TreeName::On.other(), TreeName::Off);
        assert_eq!(TreeName::Off.other(), TreeName::On);
        for expansion in Expansion::ALL {
            let levels = levels_of(expansion);
            let on = format!("{}/{}/", expansion.as_str(), TreeName::On.as_str());
            assert!(levels.starts_with(&on), "{levels}");
            assert!(!levels.contains(TreeName::Off.as_str()), "{levels}");
        }
    }
}
