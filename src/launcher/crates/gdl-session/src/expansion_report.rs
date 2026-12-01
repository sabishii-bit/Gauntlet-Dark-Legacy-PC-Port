//! What the headless modes print of the Legends expansions in an installation: each expansion's
//! state, as text or as JSON. Each report is a function of the values the install crate gives
//! alone, so that every line of it can be held to the value it tells.

use gdl_install::catalog::UsedCopy;
use gdl_install::expansions::{ExpansionReceipt, ExpansionSource, ExpansionState, ExpansionStatus};
use serde::Serialize;

use crate::codes;
use crate::headless::{LIST_SEPARATOR, NOWHERE, YES, answer, json_report, shown, text_report};

/// The schema of the expansions report `--expansions --json` writes.
pub const EXPANSIONS_REPORT_SCHEMA: u32 = 1;

/// The states `statuses` as `--expansions` writes them in text, one expansion after another in the
/// order given, each a `name: value` line for each field that holds something: the expansion, its
/// state, the reason that decided it, the state's code and the detail, when there are; the trees
/// that stand; what the receipt records, when one reads: how far the tree was held, its layout,
/// when it was installed and last checked, whether it was found whole, the dump's name, or `none`
/// for a tree adopted as it was found, and the dump's path, when the receipt remembers it; the
/// names in the expansion's folder that are not the launcher's, and those that differ from its
/// own in letter case alone; `cleanupPending: yes` when a change's cleanup is left; and the copy
/// the game would use, by its place and its folder, or `none`, told for every state but
/// `unavailable`, where no installation is there to start the game in. Each value is written as
/// a text report writes a value, since a folder's names and a receipt's records may hold any
/// character.
pub(crate) fn status_text(statuses: &[ExpansionStatus]) -> String {
    statuses
        .iter()
        .map(|status| text_report(status_lines(status)))
        .collect()
}

/// The report `--expansions --json` writes of the installation at `root`, as a report shows a
/// path, whose expansions' states are `statuses`: every field of each, the receipt as it reads,
/// and the copy the game would use with its count of maps, as pretty JSON ending in a line end.
pub(crate) fn status_json(root: &str, statuses: &[ExpansionStatus]) -> String {
    json_report(&ExpansionsView {
        schema: EXPANSIONS_REPORT_SCHEMA,
        path: root,
        expansions: statuses.iter().map(ExpansionView::of).collect(),
    })
}

/// The lines `--expansions` writes in text of the expansion `status` tells of, in the report's
/// order, leaving out what holds nothing.
fn status_lines(status: &ExpansionStatus) -> Vec<(&'static str, String)> {
    let mut lines = vec![
        ("expansion", status.expansion.as_str().to_owned()),
        ("state", status.state.as_str().to_owned()),
    ];
    lines.extend(
        status
            .reason
            .map(|reason| ("reason", reason.as_str().to_owned())),
    );
    lines.extend(codes::expansion_state(status.state).map(|code| ("code", code.to_owned())));
    lines.extend(status.detail.clone().map(|detail| ("detail", detail)));
    if !status.trees.is_empty() {
        let trees: Vec<&str> = status.trees.iter().map(|tree| tree.as_str()).collect();
        lines.push(("trees", trees.join(LIST_SEPARATOR)));
    }
    if let Some(receipt) = &status.receipt {
        receipt_lines(receipt, &mut lines);
    }
    if !status.unknown_names.is_empty() {
        lines.push(("unknownNames", status.unknown_names.join(LIST_SEPARATOR)));
    }
    if !status.variants.is_empty() {
        lines.push(("variants", status.variants.join(LIST_SEPARATOR)));
    }
    if status.cleanup_pending {
        lines.push(("cleanupPending", YES.to_owned()));
    }
    // Without an installation there is no game to start, so no copy it would use.
    if status.state != ExpansionState::Unavailable {
        let used = status
            .used
            .as_ref()
            .map_or_else(|| NOWHERE.to_owned(), used_line);
        lines.push(("used", used));
    }
    lines
}

/// Adds to `lines` what the text report tells of `receipt`, in its order: how far the tree was
/// held, its layout, when it was installed and last checked, whether it was found whole, the
/// dump's name or `none`, and the dump's path when the receipt remembers it.
fn receipt_lines(receipt: &ExpansionReceipt, lines: &mut Vec<(&'static str, String)>) {
    lines.push(("verified", receipt.verified.clone()));
    lines.push(("layout", receipt.layout.to_string()));
    lines.push(("installed", receipt.installed.clone()));
    lines.push(("checked", receipt.checked.clone()));
    lines.push(("intact", answer(Some(receipt.intact))));
    let (name, path) = match &receipt.source {
        Some(ExpansionSource::Cartridge(source)) => (source.name.as_str(), source.path.as_deref()),
        Some(ExpansionSource::Disc(source)) => (source.name.as_str(), source.path.as_deref()),
        None => (NOWHERE, None),
    };
    lines.push(("source", name.to_owned()));
    lines.extend(path.map(|path| ("dumpPath", path.to_owned())));
}

/// The copy the game would use as a text report's line gives it: its place, then its folder.
fn used_line(used: &UsedCopy) -> String {
    format!("{} {}", used.place.as_str(), shown(&used.levels))
}

/// What `--expansions --json` reports of an installation's folder.
#[derive(Serialize)]
struct ExpansionsView<'a> {
    /// The report's schema.
    schema: u32,
    /// The folder, absolute and without a verbatim prefix.
    path: &'a str,
    /// Each expansion's state, in the order given.
    expansions: Vec<ExpansionView<'a>>,
}

/// What `--expansions --json` reports of one expansion, field by field in the order of the
/// report, each under its camelCase name.
#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct ExpansionView<'a> {
    /// The expansion, by its folder's name.
    expansion: &'static str,
    /// Its state.
    state: &'static str,
    /// The reason that decided the state, when one did.
    reason: Option<&'static str>,
    /// The code of the problem the state shows, when it shows one.
    code: Option<&'static str>,
    /// What decided the state, as technical detail, when there is more to say.
    detail: Option<&'a str>,
    /// The trees that stand, the one that is on first.
    trees: Vec<&'static str>,
    /// The names in the expansion's folder that are not the launcher's.
    unknown_names: &'a [String],
    /// The names that differ from the launcher's in letter case alone.
    variants: &'a [String],
    /// Whether a change stands with its cleanup left.
    cleanup_pending: bool,
    /// The receipt, as it reads, when it reads as this launcher's.
    receipt: Option<&'a ExpansionReceipt>,
    /// The copy the game would use, if any.
    used: Option<UsedView>,
}

/// What `--expansions --json` reports of the copy the game would use.
#[derive(Serialize)]
struct UsedView {
    /// Where it lies against the installation.
    place: &'static str,
    /// The folder its maps lie in, shown as the report's `path` is.
    levels: String,
    /// How many usable maps it holds.
    maps: usize,
}

impl<'a> ExpansionView<'a> {
    /// The report of `status`.
    fn of(status: &'a ExpansionStatus) -> ExpansionView<'a> {
        ExpansionView {
            expansion: status.expansion.as_str(),
            state: status.state.as_str(),
            reason: status.reason.map(|reason| reason.as_str()),
            code: codes::expansion_state(status.state),
            detail: status.detail.as_deref(),
            trees: status.trees.iter().map(|tree| tree.as_str()).collect(),
            unknown_names: &status.unknown_names,
            variants: &status.variants,
            cleanup_pending: status.cleanup_pending,
            receipt: status.receipt.as_ref(),
            used: status.used.as_ref().map(|used| UsedView {
                place: used.place.as_str(),
                levels: shown(&used.levels),
                maps: used.maps,
            }),
        }
    }
}

#[cfg(test)]
mod tests {
    use std::path::PathBuf;

    use gdl_extract::Expansion;
    use gdl_install::catalog::{CopyPlace, UsedCopy};
    use gdl_install::expansions::{
        CartridgeSource, DiscSource, ExpansionReceipt, ExpansionSource, ExpansionState,
        ExpansionStatus, StatusReason, TreeName,
    };
    use serde_json::{Map, Value};

    use super::{status_json, status_text};

    /// The launcher that wrote the tests' receipts.
    const LAUNCHER: &str = "1.0.0-beta";

    /// When the tests' trees were installed.
    const INSTALLED: &str = "2026-12-01T10:03:04Z";

    /// When the tests' trees were last checked.
    const CHECKED: &str = "2026-12-02T08:00:00Z";

    /// Where the launcher's own N64 tree keeps its maps in the tests' installation.
    const N64_LEVELS: &str = "/install/n64/extracted/levels";

    /// Where the launcher's own Dreamcast tree keeps its maps in the tests' installation.
    const DREAMCAST_LEVELS: &str = "/install/dreamcast/extracted/native/levels";

    /// The Dreamcast tree's manifests.
    const DISC_MANIFESTS: [&str; 2] = ["disc-manifest.json", "native-manifest.json"];

    /// What a status of `expansion` in the state `state` holds where nothing else is told.
    fn status_of(expansion: Expansion, state: ExpansionState) -> ExpansionStatus {
        ExpansionStatus {
            expansion,
            state,
            reason: None,
            detail: None,
            trees: Vec::new(),
            receipt: None,
            unknown_names: Vec::new(),
            variants: Vec::new(),
            used: None,
            cleanup_pending: false,
        }
    }

    /// The copy at `levels`, in the place `place`, holding `maps` maps.
    fn used(place: CopyPlace, levels: &str, maps: usize) -> Option<UsedCopy> {
        Some(UsedCopy {
            levels: PathBuf::from(levels),
            place,
            maps,
        })
    }

    /// A receipt of `expansion` from `source`, held as `verified` says, with a digest of fours
    /// for each of `manifests`.
    fn receipt(
        expansion: Expansion,
        source: Option<ExpansionSource>,
        verified: &str,
        manifests: &[&str],
    ) -> ExpansionReceipt {
        ExpansionReceipt {
            schema: 1,
            min_launcher: LAUNCHER.to_owned(),
            platform: expansion.as_str().to_owned(),
            layout: 1,
            source,
            verified: verified.to_owned(),
            manifests: manifests
                .iter()
                .map(|&name| (name.to_owned(), "4".repeat(64)))
                .collect(),
            launcher: LAUNCHER.to_owned(),
            installed: INSTALLED.to_owned(),
            checked: CHECKED.to_owned(),
            intact: true,
            other: Map::new(),
        }
    }

    /// The receipt of an N64 tree installed from a ROM, whose path it remembers.
    fn cartridge_receipt() -> ExpansionReceipt {
        let source = ExpansionSource::Cartridge(CartridgeSource {
            name: "legends.z64".to_owned(),
            size: 64,
            byte_order: "big-endian".to_owned(),
            sha256: "1".repeat(64),
            canonical_sha1: "2".repeat(40),
            canonical_sha256: "3".repeat(64),
            path: Some("/dumps/legends.z64".to_owned()),
            other: Map::new(),
        });
        receipt(
            Expansion::N64,
            Some(source),
            "cartridge",
            &["manifest.json"],
        )
    }

    /// The receipt of a Dreamcast tree installed from a disc, whose sheet's path it remembers.
    fn disc_receipt() -> ExpansionReceipt {
        let source = ExpansionSource::Disc(DiscSource {
            name: "full.cue".to_owned(),
            sheet: "cue".to_owned(),
            tracks: vec![("track3.bin".to_owned(), 2352)],
            product: "T9710N".to_owned(),
            version: "V1.003".to_owned(),
            area: "U".to_owned(),
            path: Some("/dumps/full.cue".to_owned()),
            other: Map::new(),
        });
        receipt(
            Expansion::Dreamcast,
            Some(source),
            "fingerprints",
            &DISC_MANIFESTS,
        )
    }

    /// The lines of a text report that tell what [`cartridge_receipt`] records, its last check
    /// having found the tree whole as `intact` says.
    fn cartridge_lines(intact: &str) -> String {
        format!(
            "verified: cartridge\nlayout: 1\ninstalled: {INSTALLED}\nchecked: {CHECKED}\n\
             intact: {intact}\nsource: legends.z64\ndumpPath: /dumps/legends.z64\n"
        )
    }

    /// The lines of a text report that tell what [`disc_receipt`] records.
    fn disc_lines() -> String {
        format!(
            "verified: fingerprints\nlayout: 1\ninstalled: {INSTALLED}\nchecked: {CHECKED}\n\
             intact: yes\nsource: full.cue\ndumpPath: /dumps/full.cue\n"
        )
    }

    #[test]
    fn every_state_prints_its_lines() {
        let (on, off) = (TreeName::On, TreeName::Off);
        let forgotten = {
            let mut receipt = cartridge_receipt();
            if let Some(ExpansionSource::Cartridge(source)) = &mut receipt.source {
                source.path = None;
            }
            receipt
        };
        let adopted = receipt(Expansion::Dreamcast, None, "manifests", &DISC_MANIFESTS);
        let cases: Vec<(ExpansionStatus, String)> = vec![
            // Nothing of the expansion's, while a copy above the installation is what the game
            // would use.
            (
                ExpansionStatus {
                    used: used(CopyPlace::Above, "/games/n64/extracted/levels", 1),
                    ..status_of(Expansion::N64, ExpansionState::Absent)
                },
                "expansion: n64\nstate: absent\nused: above /games/n64/extracted/levels\n"
                    .to_owned(),
            ),
            (
                ExpansionStatus {
                    reason: Some(StatusReason::JobLeft),
                    detail: Some("install staged".to_owned()),
                    ..status_of(Expansion::Dreamcast, ExpansionState::Installing)
                },
                "expansion: dreamcast\nstate: installing\nreason: jobLeft\n\
                 detail: install staged\nused: none\n"
                    .to_owned(),
            ),
            (
                ExpansionStatus {
                    trees: vec![on],
                    receipt: Some(cartridge_receipt()),
                    used: used(CopyPlace::Own, N64_LEVELS, 2),
                    ..status_of(Expansion::N64, ExpansionState::On)
                },
                format!(
                    "expansion: n64\nstate: on\ntrees: extracted\n{}used: own {N64_LEVELS}\n",
                    cartridge_lines("yes")
                ),
            ),
            (
                ExpansionStatus {
                    trees: vec![off],
                    receipt: Some(disc_receipt()),
                    ..status_of(Expansion::Dreamcast, ExpansionState::Off)
                },
                format!(
                    "expansion: dreamcast\nstate: off\ntrees: extracted.off\n{}used: none\n",
                    disc_lines()
                ),
            ),
            // A last check that found damage, which the receipt records.
            (
                ExpansionStatus {
                    reason: Some(StatusReason::LastCheckFailed),
                    detail: Some(format!("checked {CHECKED}")),
                    trees: vec![on],
                    receipt: Some(ExpansionReceipt {
                        intact: false,
                        ..cartridge_receipt()
                    }),
                    used: used(CopyPlace::Own, N64_LEVELS, 2),
                    ..status_of(Expansion::N64, ExpansionState::Damaged)
                },
                format!(
                    "expansion: n64\nstate: damaged\nreason: lastCheckFailed\n\
                     code: expansion.damaged\ndetail: checked {CHECKED}\ntrees: extracted\n{}\
                     used: own {N64_LEVELS}\n",
                    cartridge_lines("no")
                ),
            ),
            // A tree whose dump's path the player had the launcher forget.
            (
                ExpansionStatus {
                    detail: Some("layout 1 of 2".to_owned()),
                    trees: vec![on],
                    receipt: Some(forgotten),
                    used: used(CopyPlace::Own, N64_LEVELS, 2),
                    ..status_of(Expansion::N64, ExpansionState::Outdated)
                },
                format!(
                    "expansion: n64\nstate: outdated\ncode: expansion.layoutOutdated\n\
                     detail: layout 1 of 2\ntrees: extracted\nverified: cartridge\nlayout: 1\n\
                     installed: {INSTALLED}\nchecked: {CHECKED}\nintact: yes\n\
                     source: legends.z64\nused: own {N64_LEVELS}\n"
                ),
            ),
            (
                ExpansionStatus {
                    trees: vec![on],
                    receipt: Some(disc_receipt()),
                    used: used(
                        CopyPlace::GameFolder,
                        "/install/Gauntlet/dreamcast/extracted/native/levels",
                        1,
                    ),
                    ..status_of(Expansion::Dreamcast, ExpansionState::Shadowed)
                },
                format!(
                    "expansion: dreamcast\nstate: shadowed\ncode: expansion.shadowed\n\
                     trees: extracted\n{}\
                     used: gameFolder /install/Gauntlet/dreamcast/extracted/native/levels\n",
                    disc_lines()
                ),
            ),
            // A tree the launcher did not write, beside names of the player's, one of them
            // holding a line end, which the report writes as its escape, and a name of the
            // launcher's in another letter case.
            (
                ExpansionStatus {
                    trees: vec![on],
                    unknown_names: vec!["notes\nstate: on".to_owned(), "notes.txt".to_owned()],
                    variants: vec!["N64".to_owned()],
                    used: used(CopyPlace::Own, N64_LEVELS, 2),
                    ..status_of(Expansion::N64, ExpansionState::Foreign)
                },
                format!(
                    "expansion: n64\nstate: foreign\ncode: expansion.foreign\ntrees: extracted\n\
                     unknownNames: notes\\nstate: on, notes.txt\nvariants: N64\n\
                     used: own {N64_LEVELS}\n"
                ),
            ),
            // Both trees, under the receipt of a tree adopted as it was found, which names no
            // dump.
            (
                ExpansionStatus {
                    trees: vec![on, off],
                    receipt: Some(adopted),
                    used: used(CopyPlace::Own, DREAMCAST_LEVELS, 2),
                    ..status_of(Expansion::Dreamcast, ExpansionState::Conflict)
                },
                format!(
                    "expansion: dreamcast\nstate: conflict\ncode: expansion.toggleConflict\n\
                     trees: extracted, extracted.off\nverified: manifests\nlayout: 1\n\
                     installed: {INSTALLED}\nchecked: {CHECKED}\nintact: yes\nsource: none\n\
                     used: own {DREAMCAST_LEVELS}\n"
                ),
            ),
            // A later launcher's receipt, beside a change whose cleanup is left.
            (
                ExpansionStatus {
                    reason: Some(StatusReason::ReceiptNewer),
                    trees: vec![on],
                    cleanup_pending: true,
                    ..status_of(Expansion::N64, ExpansionState::Newer)
                },
                "expansion: n64\nstate: newer\nreason: receiptNewer\ncode: state.newerLauncher\n\
                 trees: extracted\ncleanupPending: yes\nused: none\n"
                    .to_owned(),
            ),
            // No installation: no game to start, and so no copy it would use.
            (
                ExpansionStatus {
                    reason: Some(StatusReason::NoInstallation),
                    detail: Some("empty".to_owned()),
                    ..status_of(Expansion::Dreamcast, ExpansionState::Unavailable)
                },
                "expansion: dreamcast\nstate: unavailable\nreason: noInstallation\n\
                 code: expansion.baseMissing\ndetail: empty\n"
                    .to_owned(),
            ),
        ];
        let states: Vec<ExpansionState> = cases.iter().map(|(status, _)| status.state).collect();
        assert_eq!(states, ExpansionState::ALL, "every state, each once");
        for (status, lines) in &cases {
            let text = status_text(std::slice::from_ref(status));
            assert_eq!(&text, lines, "{}", status.state.as_str());
        }
        // Several expansions' lines follow one another in the order given, each beginning with
        // the expansion's own line.
        let statuses: Vec<ExpansionStatus> =
            cases.iter().map(|(status, _)| status.clone()).collect();
        let all: String = cases.iter().map(|(_, lines)| lines.as_str()).collect();
        assert_eq!(status_text(&statuses), all);
        assert_eq!(status_text(&[]), "");
    }

    #[test]
    fn a_status_report_in_json_is_byte_for_byte() {
        // A tree that is on, whose receipt holds a key of a later launcher's, kept as it reads;
        // and a receipt that cannot be read, beside the player's names and a change's cleanup.
        let mut kept = cartridge_receipt();
        let later = Value::from("a later launcher's");
        kept.other.insert("note".to_owned(), later);
        let statuses = [
            ExpansionStatus {
                trees: vec![TreeName::On],
                receipt: Some(kept),
                used: used(CopyPlace::Own, N64_LEVELS, 2),
                ..status_of(Expansion::N64, ExpansionState::On)
            },
            ExpansionStatus {
                reason: Some(StatusReason::ReceiptUnreadable),
                detail: Some("Unreadable expansion receipt: \"quoted\"".to_owned()),
                unknown_names: vec!["notes.txt".to_owned()],
                variants: vec!["Dreamcast".to_owned()],
                cleanup_pending: true,
                ..status_of(Expansion::Dreamcast, ExpansionState::Damaged)
            },
        ];
        let expected = r#"{
  "schema": 1,
  "path": "/install",
  "expansions": [
    {
      "expansion": "n64",
      "state": "on",
      "reason": null,
      "code": null,
      "detail": null,
      "trees": [
        "extracted"
      ],
      "unknownNames": [],
      "variants": [],
      "cleanupPending": false,
      "receipt": {
        "schema": 1,
        "minLauncher": "1.0.0-beta",
        "platform": "n64",
        "layout": 1,
        "source": {
          "name": "legends.z64",
          "size": 64,
          "byteOrder": "big-endian",
          "sha256": "<ones>",
          "canonicalSha1": "<twos>",
          "canonicalSha256": "<threes>",
          "path": "/dumps/legends.z64"
        },
        "verified": "cartridge",
        "manifests": {
          "manifest.json": "<fours>"
        },
        "launcher": "1.0.0-beta",
        "installed": "2026-12-01T10:03:04Z",
        "checked": "2026-12-02T08:00:00Z",
        "intact": true,
        "note": "a later launcher's"
      },
      "used": {
        "place": "own",
        "levels": "/install/n64/extracted/levels",
        "maps": 2
      }
    },
    {
      "expansion": "dreamcast",
      "state": "damaged",
      "reason": "receiptUnreadable",
      "code": "expansion.damaged",
      "detail": "Unreadable expansion receipt: \"quoted\"",
      "trees": [],
      "unknownNames": [
        "notes.txt"
      ],
      "variants": [
        "Dreamcast"
      ],
      "cleanupPending": true,
      "receipt": null,
      "used": null
    }
  ]
}
"#
        .replace("<ones>", &"1".repeat(64))
        .replace("<twos>", &"2".repeat(40))
        .replace("<threes>", &"3".repeat(64))
        .replace("<fours>", &"4".repeat(64));
        assert_eq!(status_json("/install", &statuses), expected);
        // What it reports of the receipt reads back as the receipt itself.
        let parsed: Value = serde_json::from_str(&expected).unwrap();
        let told = parsed["expansions"][0]["receipt"].clone();
        let receipt: ExpansionReceipt = serde_json::from_value(told).unwrap();
        assert_eq!(Some(receipt), statuses[0].receipt);
    }
}
