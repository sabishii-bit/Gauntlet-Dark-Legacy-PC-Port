//! What the headless modes print of the Legends expansions in an installation: each expansion's
//! state, as text or as JSON; what a change to one would do; and what a change that stands did.
//! Each report is a function of the values the install crate gives alone, so that every line of it
//! can be held to the value it tells.

use gdl_extract::{DamageKind, Expansion};
use gdl_install::catalog::UsedCopy;
use gdl_install::expansions::{
    ChangePlan, ChangeRequest, EXPANSION_RECEIPT, ExpansionChecked, ExpansionInstalled,
    ExpansionNotice, ExpansionPlan, ExpansionReceipt, ExpansionRecorded, ExpansionRemoved,
    ExpansionSource, ExpansionState, ExpansionStatus, ExpansionSwitched, StatusReason, TreeName,
};
use serde::Serialize;

use crate::codes;
use crate::headless::{LIST_SEPARATOR, NOWHERE, YES, answer, json_report, shown, text_report};

/// The schema of the expansions report `--expansions --json` writes.
pub const EXPANSIONS_REPORT_SCHEMA: u32 = 1;

/// The action of `--expansion` that installs an expansion where none stands, from the dump after
/// it.
pub(crate) const ADD: &str = "add";

/// The action of `--expansion` that puts a new tree from the dump after it in place of what stands
/// of an expansion.
pub(crate) const REPAIR: &str = "repair";

/// The action of `--expansion` that checks an expansion's tree, and the word a plan names a check
/// by.
pub(crate) const CHECK: &str = "check";

/// The action of `--expansion` that keeps one of an expansion's two trees, and the word a plan
/// names that change by.
pub(crate) const KEEP: &str = "keep";

/// The action of `--expansion` that removes an expansion, and the word a plan names a removal by.
pub(crate) const REMOVE: &str = "remove";

/// The action of `--expansion` that adopts a tree copied in by hand, and the word a plan names an
/// adoption by.
pub(crate) const ADOPT: &str = "adopt";

/// The action of `--expansion` that forgets the path of the dump an expansion's receipt
/// remembers, and the word a plan names that change by.
pub(crate) const FORGET: &str = "forget";

/// The tree of an expansion that is on, as `--expansion` names it: the action that switches the
/// expansion on, and the tree `check` and `keep` take.
pub(crate) const ON: &str = "on";

/// The tree of an expansion that is off, as `--expansion` names it: the action that switches the
/// expansion off, and the tree `check` and `keep` take.
pub(crate) const OFF: &str = "off";

/// The word a plan names a switch of an expansion by.
const SWITCH: &str = "switch";

/// How a plan says the change asked for would change nothing.
const NOTHING: &str = "nothing";

/// Why a forget's plan would change nothing: the receipt remembers no dump's path.
const NO_DUMP_PATH: &str = "no dump path";

/// How a check's report says the tree it read was found whole.
const INTACT: &str = "intact";

/// How a check's report says the tree it read was found damaged.
const DAMAGED: &str = "damaged";

/// How a check's report says each manifest has the digest the receipt pins it to.
const PINS_HOLD: &str = "hold";

/// How a check's report says a manifest's digest differs from the one the receipt pins.
const PINS_DIFFER: &str = "differ";

/// The tree `word` names as `--expansion` names a tree: `on` or `off`; `None` for any other word.
pub(crate) fn tree_named(word: &str) -> Option<TreeName> {
    match word {
        ON => Some(TreeName::On),
        OFF => Some(TreeName::Off),
        _ => None,
    }
}

/// The word a plan names the change `request` asks for by: a switch's whichever way it goes.
pub(crate) fn request_word(request: ChangeRequest) -> &'static str {
    match request {
        ChangeRequest::Remove => REMOVE,
        ChangeRequest::Keep(_) => KEEP,
        ChangeRequest::Enable(_) => SWITCH,
        ChangeRequest::Check(_) => CHECK,
        ChangeRequest::Forget => FORGET,
        ChangeRequest::Adopt => ADOPT,
    }
}

/// How `--expansion` names the way a switch goes: on when `enabled`, else off.
fn switch_word(enabled: bool) -> &'static str {
    if enabled { ON } else { OFF }
}

/// Whether an expansion's status `status` shows a change of its own left unfinished, its journal
/// standing uncommitted, which the next change, or the next start, recovers first.
fn job_left(status: &ExpansionStatus) -> bool {
    status.state == ExpansionState::Installing && status.reason == Some(StatusReason::JobLeft)
}

/// What `--expansion add` or `--expansion repair` prints of `plan` without `--yes`, each a
/// `name: value` line: `plan: <add|repair|replace> <expansion>`, the tree it publishes, how far it
/// holds the tree, the bytes the tree takes, the bytes the change needs and those the volume of
/// the launcher's state has, the bytes of the tree a repair or a replace puts aside when one
/// stands, the rule the room stands by, and `recoveryPending: yes` when a change of the
/// expansion's own was left unfinished, which the change recovers first.
pub(crate) fn plan_text(plan: &ExpansionPlan) -> String {
    let mut lines = vec![
        (
            "plan",
            format!("{} {}", plan.change.as_str(), plan.expansion.as_str()),
        ),
        ("tree", plan.tree.as_str().to_owned()),
        ("verified", plan.verified.as_str().to_owned()),
        ("treeBytes", plan.tree_bytes.to_string()),
        ("neededBytes", plan.needed_bytes.to_string()),
        ("availableBytes", plan.available_bytes.to_string()),
    ];
    lines.extend(plan.old_bytes.map(|bytes| ("oldBytes", bytes.to_string())));
    lines.push(("space", plan.space.as_str().to_owned()));
    lines.extend(recovery_pending(&plan.status));
    text_report(lines)
}

/// What `--expansion` prints of the plan of any change but an install or a repair, `plan`, without
/// `--yes`, each a `name: value` line. A change that would change nothing is `plan: nothing
/// (<state>)`, the state the expansion stands in, or for a forget `plan: nothing (no dump path)`.
/// Otherwise `plan: <change> <expansion>`, then for a discard that would read the tree it keeps
/// and record the check in the receipt beside it `check: <tree>`, then for a removal or a discard
/// a `retire: <name>` line for each name it would take out and a `keep: <name>` line for each
/// other name it would leave, and for those, a check and an adoption `files: <n>` and `bytes: <n>`
/// of the trees it takes out or reads, unless they could not be measured. A discard names the tree
/// it keeps, a check and an adoption the tree they read, a switch the way it goes and a forget the
/// path it forgets. Last comes `recoveryPending: yes` when a change of the expansion's own was left
/// unfinished, which the change recovers first.
pub(crate) fn change_plan_text(plan: &ChangePlan) -> String {
    let expansion = plan.expansion.as_str();
    let mut lines = Vec::new();
    if plan.nothing_to_do {
        let why = match plan.request {
            ChangeRequest::Forget => NO_DUMP_PATH,
            _ => plan.status.state.as_str(),
        };
        lines.push(("plan", format!("{NOTHING} ({why})")));
    } else {
        let word = request_word(plan.request);
        let tree = plan.tree.map_or(NOWHERE, TreeName::as_str);
        let named = match plan.request {
            ChangeRequest::Remove => format!("{word} {expansion}"),
            ChangeRequest::Enable(enabled) => {
                format!("{word} {expansion} {}", switch_word(enabled))
            }
            ChangeRequest::Forget => {
                let path = plan
                    .status
                    .receipt
                    .as_ref()
                    .and_then(ExpansionReceipt::remembered_path);
                format!("{word} {expansion} {}", path.unwrap_or(NOWHERE))
            }
            ChangeRequest::Keep(_) | ChangeRequest::Check(_) | ChangeRequest::Adopt => {
                format!("{word} {expansion} {tree}")
            }
        };
        lines.push(("plan", named));
        // A discard takes out the tree not kept alone: the receipt it would put anew in place
        // records the check of the tree it keeps.
        let discard = matches!(plan.request, ChangeRequest::Keep(_));
        let rewritten = |name: &String| discard && name == EXPANSION_RECEIPT;
        if plan.moved.iter().any(rewritten) {
            lines.push((CHECK, tree.to_owned()));
        }
        if matches!(plan.request, ChangeRequest::Remove | ChangeRequest::Keep(_)) {
            let retired = plan.moved.iter().filter(|&name| !rewritten(name));
            lines.extend(retired.map(|name| ("retire", name.clone())));
            lines.extend(plan.kept.iter().map(|name| ("keep", name.clone())));
        }
        if let Some(size) = plan.size {
            lines.push(("files", size.files.to_string()));
            lines.push(("bytes", size.bytes.to_string()));
        }
    }
    lines.extend(recovery_pending(&plan.status));
    text_report(lines)
}

/// The line a plan ends with when `status` shows a change of the expansion's own left unfinished:
/// `recoveryPending: yes`; none otherwise.
fn recovery_pending(status: &ExpansionStatus) -> Option<(&'static str, String)> {
    job_left(status).then(|| ("recoveryPending", YES.to_owned()))
}

/// What `--expansion add --yes` or `--expansion repair --yes` prints of the tree it put in place,
/// `installed`, each a `name: value` line: `installed: <expansion> <add|repair|replace> <tree>`,
/// how far the receipt says the tree was held, and a `notice: <code> (<rule>): <detail>` line for
/// each notice, in the order the change met them.
pub(crate) fn installed_text(installed: &ExpansionInstalled) -> String {
    let mut lines = vec![
        (
            "installed",
            format!(
                "{} {} {}",
                installed.expansion.as_str(),
                installed.change.as_str(),
                installed.tree.as_str()
            ),
        ),
        ("verified", installed.receipt.verified.clone()),
    ];
    lines.extend(notice_lines(&installed.notices));
    text_report(lines)
}

/// What `--expansion remove --yes`, or `--expansion keep <tree> --yes` keeping the tree `kept`,
/// prints of what it took out, `removed`, each a `name: value` line: `removed: <expansion>`, or
/// `kept: <expansion> <tree>` followed, where the discard read the tree it kept and recorded the
/// check in the receipt, by the check's lines as [`checked_text`] writes them but its notices; a
/// `retired: <name>` line for each name it took out of the expansion's folder, a `kept: <name>`
/// line for each other name it left there, and a `notice: <code> (<rule>): <detail>` line for each
/// notice, the check's first. A discard that found the tree to keep standing alone changed
/// nothing, and is `unchanged: <expansion> <tree>` alone.
pub(crate) fn removed_text(removed: &ExpansionRemoved, kept: Option<TreeName>) -> String {
    let expansion = removed.expansion.as_str();
    let mut lines = match kept {
        // Only a discard ever takes out nothing: a removal finds a name to take or is refused.
        Some(tree) if removed.retired.is_empty() && removed.notices.is_empty() => {
            return text_report(vec![(
                "unchanged",
                format!("{expansion} {}", tree.as_str()),
            )]);
        }
        Some(tree) => vec![("kept", format!("{expansion} {}", tree.as_str()))],
        None => vec![("removed", expansion.to_owned())],
    };
    if let Some(checked) = &removed.checked {
        lines.extend(check_lines(checked));
    }
    lines.extend(removed.retired.iter().map(|name| ("retired", name.clone())));
    lines.extend(removed.kept.iter().map(|name| ("kept", name.clone())));
    if let Some(checked) = &removed.checked {
        lines.extend(notice_lines(&checked.notices));
    }
    lines.extend(notice_lines(&removed.notices));
    text_report(lines)
}

/// What `--expansion on --yes` or `--expansion off --yes` prints once `expansion` stands as it
/// asked, as the switch `switched` tells it. A switch that renamed the tree is
/// `switched: <expansion> <state>`, the state it left the expansion in: `on` or `off`, or for
/// instance `shadowed` where the game would use another copy of its maps first, or `damaged` where
/// it finds none in the tree; but where the switch's journal was left for the next start, which
/// the state then tells, the way it was switched, `on` or `off`. A switch that found the tree
/// asked for standing changed nothing, and is `unchanged: <expansion> <tree>`. Then comes a
/// `notice: <code> (<rule>): <detail>` line for each notice, among them the journal left.
pub(crate) fn switched_text(expansion: Expansion, switched: &ExpansionSwitched) -> String {
    let expansion = expansion.as_str();
    let made = if !switched.renamed {
        (
            "unchanged",
            format!("{expansion} {}", switched.tree.as_str()),
        )
    } else if job_left(&switched.status) {
        let enabled = switched.tree == TreeName::On;
        ("switched", format!("{expansion} {}", switch_word(enabled)))
    } else {
        let state = switched.status.state.as_str();
        ("switched", format!("{expansion} {state}"))
    };
    let mut lines = vec![made];
    lines.extend(notice_lines(&switched.notices));
    text_report(lines)
}

/// What `--expansion adopt --yes` prints of the receipt it wrote for `expansion`, as `adopted`
/// tells it: `adopted: <expansion> <verified>`, how far the check held the tree, and a
/// `notice: <code> (<rule>): <detail>` line for each notice, among them the adoption's journal
/// left for the next start.
pub(crate) fn adopted_text(expansion: Expansion, adopted: &ExpansionRecorded) -> String {
    let mut lines = vec![(
        "adopted",
        format!("{} {}", expansion.as_str(), adopted.receipt.verified),
    )];
    lines.extend(notice_lines(&adopted.notices));
    text_report(lines)
}

/// What `--expansion check --yes` prints of the check `checked`, each a `name: value` line:
/// `checked: <expansion> <tree> intact|damaged`; `pins: hold`, `pins: differ` or `pins: none`,
/// whether each manifest read has the digest the receipt pins it to, `none` where no receipt of
/// this launcher's stands beside the tree alone; a `damage: <path> <kind>` line for each thing
/// wrong, in the order the check found them; an `extra: <path>` line for each entry nothing
/// expects; and a `notice: <code> (<rule>): <detail>` line for each notice, among them the check's
/// journal left for the next start.
pub(crate) fn checked_text(checked: &ExpansionChecked) -> String {
    let mut lines = check_lines(checked);
    lines.extend(notice_lines(&checked.notices));
    text_report(lines)
}

/// The lines [`checked_text`] writes of the check `checked` before its notices.
fn check_lines(checked: &ExpansionChecked) -> Vec<(&'static str, String)> {
    let report = &checked.report;
    let found = if report.is_intact() { INTACT } else { DAMAGED };
    let pins = match checked.pins_hold {
        Some(true) => PINS_HOLD,
        Some(false) => PINS_DIFFER,
        None => NOWHERE,
    };
    let mut lines = vec![
        (
            "checked",
            format!(
                "{} {} {found}",
                report.expansion.as_str(),
                checked.tree.as_str()
            ),
        ),
        ("pins", pins.to_owned()),
    ];
    lines.extend(report.damage.iter().map(|damage| {
        let kind = damage_kind(&damage.kind);
        ("damage", format!("{} {kind}", damage.path))
    }));
    lines.extend(report.extra.iter().map(|path| ("extra", path.clone())));
    lines
}

/// What `--expansion forget --yes` prints once `expansion`'s receipt remembers no dump's path:
/// `forgotten: <expansion>`, and a `notice: <code> (<rule>): <detail>` line for each of
/// `notices`.
pub(crate) fn forgotten_text(expansion: Expansion, notices: &[ExpansionNotice]) -> String {
    let mut lines = vec![("forgotten", expansion.as_str().to_owned())];
    lines.extend(notice_lines(notices));
    text_report(lines)
}

/// How a check's report names what is wrong with a file, `kind`, in camelCase: `missing`,
/// `notAFile`, `size <expected> <found>`, `digest`, `fingerprint`, `unlisted`, or
/// `letterCase <found>`, the path the tree holds in its stead.
fn damage_kind(kind: &DamageKind) -> String {
    match kind {
        DamageKind::Missing => "missing".to_owned(),
        DamageKind::NotAFile => "notAFile".to_owned(),
        DamageKind::Size { expected, found } => format!("size {expected} {found}"),
        DamageKind::Digest => "digest".to_owned(),
        DamageKind::Fingerprint => "fingerprint".to_owned(),
        DamageKind::Unlisted => "unlisted".to_owned(),
        DamageKind::LetterCase { found } => format!("letterCase {found}"),
    }
}

/// A `notice: <code> (<rule>): <detail>` line for each of `notices`, in their order.
fn notice_lines<'a>(
    notices: impl IntoIterator<Item = &'a ExpansionNotice>,
) -> impl Iterator<Item = (&'static str, String)> {
    notices
        .into_iter()
        .map(|notice| ("notice", notice_line(notice)))
}

/// A notice of a change to an expansion that stands as its report's line gives it:
/// `<code> (<rule>): <detail>`, the code as [`codes::expansion_notice`] gives it; a cleanup left
/// with what stopped it, and another copy the game would use by its place and its folder.
fn notice_line(notice: &ExpansionNotice) -> String {
    let detail = match notice {
        ExpansionNotice::CleanupLeft { detail } => detail.to_string(),
        ExpansionNotice::Shadowed(used) => used_line(used),
    };
    let code = codes::expansion_notice(notice);
    format!("{code} ({}): {detail}", notice.rule())
}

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
    let name = match &receipt.source {
        Some(ExpansionSource::Cartridge(source)) => source.name.as_str(),
        Some(ExpansionSource::Disc(source)) => source.name.as_str(),
        None => NOWHERE,
    };
    lines.push(("source", name.to_owned()));
    lines.extend(
        receipt
            .remembered_path()
            .map(|path| ("dumpPath", path.to_owned())),
    );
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

    use gdl_extract::{Damage, DamageKind, Expansion, VerifyLevel, VerifyReport};
    use gdl_install::catalog::{CopyPlace, UsedCopy};
    use gdl_install::expansions::{
        CartridgeSource, ChangePlan, ChangeRequest, DiscSource, ExpansionChecked,
        ExpansionInstalled, ExpansionNotice, ExpansionPlan, ExpansionReceipt, ExpansionRecorded,
        ExpansionRemoved, ExpansionSource, ExpansionState, ExpansionStatus, ExpansionSwitched,
        PlannedChange, SpaceRule, StatusReason, TreeName, TreeSize, VerifiedBy,
    };
    use serde_json::{Map, Value};

    use super::{
        adopted_text, change_plan_text, checked_text, forgotten_text, installed_text, plan_text,
        removed_text, request_word, status_json, status_text, switched_text, tree_named,
    };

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

    /// The status of an expansion whose change of its own was left unfinished, its journal
    /// recording that change, `told`, as a status tells it.
    fn job_left(expansion: Expansion, told: &str) -> ExpansionStatus {
        ExpansionStatus {
            reason: Some(StatusReason::JobLeft),
            detail: Some(told.to_owned()),
            ..status_of(expansion, ExpansionState::Installing)
        }
    }

    /// The names `names`, as a plan or a change lists them.
    fn names(names: &[&str]) -> Vec<String> {
        names.iter().map(|&name| name.to_owned()).collect()
    }

    /// A cleanup left with `detail`, as a change that stands tells it.
    fn cleanup_left(detail: &str) -> ExpansionNotice {
        ExpansionNotice::CleanupLeft {
            detail: detail.into(),
        }
    }

    #[test]
    fn a_plan_prints_its_space_rule() {
        // An install where nothing of the expansion stands, with room for its tree.
        let add = ExpansionPlan {
            expansion: Expansion::N64,
            change: PlannedChange::Add,
            tree: TreeName::On,
            verified: VerifiedBy::Cartridge,
            tree_bytes: 1000,
            needed_bytes: 3000,
            available_bytes: 5000,
            old_bytes: None,
            space: SpaceRule::Fits,
            status: status_of(Expansion::N64, ExpansionState::Absent),
        };
        // A repair of a tree that is off, short of room beside the old tree but not once it is
        // removed, beside a change of the expansion's own that it recovers first.
        let repair = ExpansionPlan {
            expansion: Expansion::Dreamcast,
            change: PlannedChange::Repair,
            tree: TreeName::Off,
            verified: VerifiedBy::Fingerprints,
            old_bytes: Some(2500),
            available_bytes: 1000,
            space: SpaceRule::RemoveFirst,
            status: job_left(Expansion::Dreamcast, "repair staged"),
            ..add.clone()
        };
        // A replace of a tree the launcher did not write, short of room even once it is removed.
        let replace = ExpansionPlan {
            expansion: Expansion::Dreamcast,
            change: PlannedChange::Replace,
            verified: VerifiedBy::Identity,
            old_bytes: Some(100),
            available_bytes: 200,
            space: SpaceRule::Short,
            status: status_of(Expansion::Dreamcast, ExpansionState::Foreign),
            ..add.clone()
        };
        let cases = [
            (
                &add,
                "plan: add n64\ntree: extracted\nverified: cartridge\ntreeBytes: 1000\n\
                 neededBytes: 3000\navailableBytes: 5000\nspace: fits\n",
            ),
            (
                &repair,
                "plan: repair dreamcast\ntree: extracted.off\nverified: fingerprints\n\
                 treeBytes: 1000\nneededBytes: 3000\navailableBytes: 1000\noldBytes: 2500\n\
                 space: removeFirst\nrecoveryPending: yes\n",
            ),
            (
                &replace,
                "plan: replace dreamcast\ntree: extracted\nverified: identity\ntreeBytes: 1000\n\
                 neededBytes: 3000\navailableBytes: 200\noldBytes: 100\nspace: short\n",
            ),
        ];
        let rules: Vec<SpaceRule> = cases.iter().map(|(plan, _)| plan.space).collect();
        assert_eq!(rules, SpaceRule::ALL, "every rule, each once");
        let changes: Vec<PlannedChange> = cases.iter().map(|(plan, _)| plan.change).collect();
        assert_eq!(changes, PlannedChange::ALL, "every change, each once");
        for (plan, lines) in cases {
            assert_eq!(plan_text(plan), lines, "{:?}", plan.change);
        }
    }

    #[test]
    fn each_change_plan_prints_its_lines() {
        let plan = |expansion: Expansion, request: ChangeRequest| ChangePlan {
            expansion,
            request,
            nothing_to_do: false,
            tree: None,
            moved: Vec::new(),
            kept: Vec::new(),
            size: None,
            status: status_of(expansion, ExpansionState::On),
        };
        let size = |files, bytes| Some(TreeSize { files, bytes });
        let remembered = |path: Option<&str>| {
            let mut receipt = cartridge_receipt();
            if let Some(ExpansionSource::Cartridge(source)) = &mut receipt.source {
                source.path = path.map(str::to_owned);
            }
            ExpansionStatus {
                trees: vec![TreeName::On],
                receipt: Some(receipt),
                ..status_of(Expansion::N64, ExpansionState::On)
            }
        };
        let (n64, dreamcast) = (Expansion::N64, Expansion::Dreamcast);
        let cases: Vec<(ChangePlan, &str)> = vec![
            // A removal of a tree that is on, beside a file of the player's.
            (
                ChangePlan {
                    moved: names(&["extracted", "expansion.json"]),
                    kept: names(&["notes.txt"]),
                    size: size(5, 200),
                    ..plan(n64, ChangeRequest::Remove)
                },
                "plan: remove n64\nretire: extracted\nretire: expansion.json\nkeep: notes.txt\n\
                 files: 5\nbytes: 200\n",
            ),
            // A removal of both trees, one of whose walks was refused, so that their size is
            // untold, beside a change of the expansion's own that it recovers first.
            (
                ChangePlan {
                    moved: names(&["extracted", "extracted.off", "expansion.json"]),
                    status: job_left(dreamcast, "remove swapping"),
                    ..plan(dreamcast, ChangeRequest::Remove)
                },
                "plan: remove dreamcast\nretire: extracted\nretire: extracted.off\n\
                 retire: expansion.json\nrecoveryPending: yes\n",
            ),
            // The tree that is on kept, and the other put aside, beside no receipt of the
            // launcher's.
            (
                ChangePlan {
                    tree: Some(TreeName::On),
                    moved: names(&["extracted.off"]),
                    size: size(3, 30),
                    status: status_of(n64, ExpansionState::Conflict),
                    ..plan(n64, ChangeRequest::Keep(TreeName::On))
                },
                "plan: keep n64 extracted\nretire: extracted.off\nfiles: 3\nbytes: 30\n",
            ),
            // The tree that is off kept beside the launcher's receipt, which records its check
            // before the other goes.
            (
                ChangePlan {
                    tree: Some(TreeName::Off),
                    moved: names(&["extracted", "expansion.json"]),
                    kept: names(&["notes.txt"]),
                    size: size(3, 30),
                    status: status_of(dreamcast, ExpansionState::Conflict),
                    ..plan(dreamcast, ChangeRequest::Keep(TreeName::Off))
                },
                "plan: keep dreamcast extracted.off\ncheck: extracted.off\nretire: extracted\n\
                 keep: notes.txt\nfiles: 3\nbytes: 30\n",
            ),
            // The tree to keep standing alone: nothing to do.
            (
                ChangePlan {
                    nothing_to_do: true,
                    tree: Some(TreeName::Off),
                    kept: names(&["notes.txt"]),
                    status: status_of(n64, ExpansionState::Off),
                    ..plan(n64, ChangeRequest::Keep(TreeName::Off))
                },
                "plan: nothing (off)\n",
            ),
            (
                ChangePlan {
                    tree: Some(TreeName::Off),
                    moved: names(&["extracted"]),
                    ..plan(n64, ChangeRequest::Enable(false))
                },
                "plan: switch n64 off\n",
            ),
            (
                ChangePlan {
                    tree: Some(TreeName::On),
                    moved: names(&["extracted.off"]),
                    status: status_of(dreamcast, ExpansionState::Off),
                    ..plan(dreamcast, ChangeRequest::Enable(true))
                },
                "plan: switch dreamcast on\n",
            ),
            // The tree asked for standing already, behind a copy the game would use first.
            (
                ChangePlan {
                    nothing_to_do: true,
                    tree: Some(TreeName::On),
                    status: status_of(n64, ExpansionState::Shadowed),
                    ..plan(n64, ChangeRequest::Enable(true))
                },
                "plan: nothing (shadowed)\n",
            ),
            // A check writes the receipt it records itself in, which is no name it puts aside.
            (
                ChangePlan {
                    tree: Some(TreeName::On),
                    moved: names(&["expansion.json"]),
                    size: size(1520, 9),
                    ..plan(dreamcast, ChangeRequest::Check(None))
                },
                "plan: check dreamcast extracted\nfiles: 1520\nbytes: 9\n",
            ),
            (
                ChangePlan {
                    tree: Some(TreeName::Off),
                    size: size(4, 40),
                    status: status_of(n64, ExpansionState::Foreign),
                    ..plan(n64, ChangeRequest::Check(Some(TreeName::Off)))
                },
                "plan: check n64 extracted.off\nfiles: 4\nbytes: 40\n",
            ),
            // A tree that is off is adopted as it stands, off.
            (
                ChangePlan {
                    tree: Some(TreeName::Off),
                    moved: names(&["expansion.json"]),
                    size: size(6, 60),
                    status: status_of(n64, ExpansionState::Foreign),
                    ..plan(n64, ChangeRequest::Adopt)
                },
                "plan: adopt n64 extracted.off\nfiles: 6\nbytes: 60\n",
            ),
            // A forget names the path it forgets, as the receipt remembers it, written as a text
            // report writes a value.
            (
                ChangePlan {
                    moved: names(&["expansion.json"]),
                    status: remembered(Some("/dumps/legends.z64")),
                    ..plan(n64, ChangeRequest::Forget)
                },
                "plan: forget n64 /dumps/legends.z64\n",
            ),
            (
                ChangePlan {
                    moved: names(&["expansion.json"]),
                    status: remembered(Some("/dumps/a\nplan: nothing")),
                    ..plan(n64, ChangeRequest::Forget)
                },
                "plan: forget n64 /dumps/a\\nplan: nothing\n",
            ),
            (
                ChangePlan {
                    nothing_to_do: true,
                    status: remembered(None),
                    ..plan(n64, ChangeRequest::Forget)
                },
                "plan: nothing (no dump path)\n",
            ),
        ];
        for (plan, lines) in &cases {
            assert_eq!(change_plan_text(plan), *lines, "{:?}", plan.request);
        }
        // Each change by its word, a switch's whichever way it goes.
        let words: Vec<&str> = [
            ChangeRequest::Remove,
            ChangeRequest::Keep(TreeName::Off),
            ChangeRequest::Enable(true),
            ChangeRequest::Enable(false),
            ChangeRequest::Check(None),
            ChangeRequest::Forget,
            ChangeRequest::Adopt,
        ]
        .into_iter()
        .map(request_word)
        .collect();
        assert_eq!(
            words,
            [
                "remove", "keep", "switch", "switch", "check", "forget", "adopt"
            ]
        );
        assert_eq!(tree_named("on"), Some(TreeName::On));
        assert_eq!(tree_named("off"), Some(TreeName::Off));
        for other in ["On", "extracted", "both", ""] {
            assert_eq!(tree_named(other), None, "{other}");
        }
    }

    #[test]
    fn an_install_prints_its_tree_and_notices() {
        let installed = ExpansionInstalled {
            expansion: Expansion::N64,
            change: PlannedChange::Add,
            tree: TreeName::On,
            receipt: cartridge_receipt(),
            notices: Vec::new(),
        };
        assert_eq!(
            installed_text(&installed),
            "installed: n64 add extracted\nverified: cartridge\n"
        );
        // A repair of a tree that is off, whose cleanup stopped, with what stopped it holding a
        // line end, while the game would use a copy in its own folder first.
        let repaired = ExpansionInstalled {
            change: PlannedChange::Repair,
            tree: TreeName::Off,
            notices: vec![
                cleanup_left("retired-n64-AbC123xy: in use\nnotice: none"),
                ExpansionNotice::Shadowed(UsedCopy {
                    levels: PathBuf::from("/install/Gauntlet/n64/extracted/levels"),
                    place: CopyPlace::GameFolder,
                    maps: 3,
                }),
            ],
            ..installed.clone()
        };
        assert_eq!(
            installed_text(&repaired),
            "installed: n64 repair extracted.off\nverified: cartridge\n\
             notice: io.failed (cleanupLeft): retired-n64-AbC123xy: in use\\nnotice: none\n\
             notice: expansion.shadowed (shadowed): gameFolder \
             /install/Gauntlet/n64/extracted/levels\n"
        );
        let replaced = ExpansionInstalled {
            expansion: Expansion::Dreamcast,
            change: PlannedChange::Replace,
            tree: TreeName::On,
            receipt: disc_receipt(),
            notices: Vec::new(),
        };
        assert_eq!(
            installed_text(&replaced),
            "installed: dreamcast replace extracted\nverified: fingerprints\n"
        );
    }

    #[test]
    fn a_removal_prints_what_it_kept() {
        let removal = ExpansionRemoved {
            expansion: Expansion::N64,
            retired: names(&["extracted", "expansion.json"]),
            kept: names(&["notes.txt", "rom.z64"]),
            checked: None,
            notices: vec![cleanup_left("retired-n64-AbC123xy: in use")],
        };
        assert_eq!(
            removed_text(&removal, None),
            "removed: n64\nretired: extracted\nretired: expansion.json\nkept: notes.txt\n\
             kept: rom.z64\nnotice: io.failed (cleanupLeft): retired-n64-AbC123xy: in use\n"
        );
        // The tree that is off kept beside no receipt of the launcher's, and the one that was on
        // taken out.
        let discard = ExpansionRemoved {
            expansion: Expansion::Dreamcast,
            retired: names(&["extracted"]),
            kept: Vec::new(),
            checked: None,
            notices: Vec::new(),
        };
        assert_eq!(
            removed_text(&discard, Some(TreeName::Off)),
            "kept: dreamcast extracted.off\nretired: extracted\n"
        );
        // Beside the launcher's receipt, the tree kept read first and found damaged, the check's
        // journal and then the discard's retired folder left for the next start.
        let report = VerifyReport {
            expansion: Expansion::N64,
            level: VerifyLevel::Manifests,
            manifests: Vec::new(),
            checked: 4,
            bytes: 40,
            damage: vec![Damage {
                path: "levels/a.bin".to_owned(),
                kind: DamageKind::Digest,
            }],
            extra: Vec::new(),
        };
        let read = ExpansionRemoved {
            expansion: Expansion::N64,
            retired: names(&["extracted"]),
            kept: names(&["notes.txt"]),
            checked: Some(ExpansionChecked {
                tree: TreeName::Off,
                report,
                pins_hold: Some(true),
                receipt: Some(cartridge_receipt()),
                notices: vec![cleanup_left("journal/expansion-n64.json: in use")],
            }),
            notices: vec![cleanup_left("retired-n64-AbC123xy: in use")],
        };
        assert_eq!(
            removed_text(&read, Some(TreeName::Off)),
            "kept: n64 extracted.off\nchecked: n64 extracted.off damaged\npins: hold\n\
             damage: levels/a.bin digest\nretired: extracted\nkept: notes.txt\n\
             notice: io.failed (cleanupLeft): journal/expansion-n64.json: in use\n\
             notice: io.failed (cleanupLeft): retired-n64-AbC123xy: in use\n"
        );
        // The tree to keep standing alone: nothing was taken out, nor was anything to be.
        let unchanged = ExpansionRemoved {
            expansion: Expansion::N64,
            retired: Vec::new(),
            kept: names(&["notes.txt"]),
            checked: None,
            notices: Vec::new(),
        };
        assert_eq!(
            removed_text(&unchanged, Some(TreeName::On)),
            "unchanged: n64 extracted\n"
        );
    }

    #[test]
    fn a_check_prints_each_damage_and_extra() {
        let damage = |path: &str, kind| Damage {
            path: path.to_owned(),
            kind,
        };
        let report = VerifyReport {
            expansion: Expansion::Dreamcast,
            level: VerifyLevel::Fingerprints,
            manifests: Vec::new(),
            checked: 9,
            bytes: 900,
            damage: vec![
                damage("disc/A.BIN", DamageKind::Missing),
                damage("disc/B", DamageKind::NotAFile),
                damage(
                    "disc/C.BIN",
                    DamageKind::Size {
                        expected: 10,
                        found: 12,
                    },
                ),
                damage("disc/D.BIN", DamageKind::Digest),
                damage("IP.BIN", DamageKind::Fingerprint),
                damage(&"5".repeat(64), DamageKind::Unlisted),
                damage(
                    "native/levels/x.rom",
                    DamageKind::LetterCase {
                        found: "native/LEVELS/x.rom".to_owned(),
                    },
                ),
            ],
            extra: names(&["audio-wav", "notes\ntxt"]),
        };
        let damaged = ExpansionChecked {
            tree: TreeName::On,
            report,
            pins_hold: Some(false),
            receipt: Some(disc_receipt()),
            notices: Vec::new(),
        };
        assert_eq!(
            checked_text(&damaged),
            format!(
                "checked: dreamcast extracted damaged\npins: differ\ndamage: disc/A.BIN missing\n\
                 damage: disc/B notAFile\ndamage: disc/C.BIN size 10 12\n\
                 damage: disc/D.BIN digest\ndamage: IP.BIN fingerprint\n\
                 damage: {} unlisted\n\
                 damage: native/levels/x.rom letterCase native/LEVELS/x.rom\n\
                 extra: audio-wav\nextra: notes\\ntxt\n",
                "5".repeat(64)
            )
        );
        // A whole tree held to its pins, whose check's journal was left for the next start.
        let intact = ExpansionChecked {
            tree: TreeName::Off,
            report: VerifyReport {
                expansion: Expansion::N64,
                level: VerifyLevel::Manifests,
                damage: Vec::new(),
                extra: Vec::new(),
                ..damaged.report.clone()
            },
            pins_hold: Some(true),
            receipt: Some(cartridge_receipt()),
            notices: vec![cleanup_left("journal/expansion-n64.json: in use")],
        };
        assert_eq!(
            checked_text(&intact),
            "checked: n64 extracted.off intact\npins: hold\n\
             notice: io.failed (cleanupLeft): journal/expansion-n64.json: in use\n"
        );
        // A tree the launcher wrote no receipt for, which pins nothing.
        let foreign = ExpansionChecked {
            pins_hold: None,
            receipt: None,
            notices: Vec::new(),
            ..intact.clone()
        };
        assert_eq!(
            checked_text(&foreign),
            "checked: n64 extracted.off intact\npins: none\n"
        );
    }

    #[test]
    fn a_switch_an_adoption_and_a_forget_print_their_lines() {
        let off = ExpansionSwitched {
            tree: TreeName::Off,
            renamed: true,
            status: ExpansionStatus {
                trees: vec![TreeName::Off],
                ..status_of(Expansion::N64, ExpansionState::Off)
            },
            notices: Vec::new(),
        };
        assert_eq!(switched_text(Expansion::N64, &off), "switched: n64 off\n");
        // Switched on, the state it is left in is told: behind another copy the game would use
        // first, or with no map the game would list.
        let shadowed = ExpansionSwitched {
            tree: TreeName::On,
            status: status_of(Expansion::Dreamcast, ExpansionState::Shadowed),
            ..off.clone()
        };
        assert_eq!(
            switched_text(Expansion::Dreamcast, &shadowed),
            "switched: dreamcast shadowed\n"
        );
        let unusable = ExpansionSwitched {
            tree: TreeName::On,
            status: ExpansionStatus {
                reason: Some(StatusReason::NoUsableMap),
                ..status_of(Expansion::N64, ExpansionState::Damaged)
            },
            ..off.clone()
        };
        assert_eq!(
            switched_text(Expansion::N64, &unusable),
            "switched: n64 damaged\n"
        );
        // A switch whose journal could not be removed once the tree was renamed stands, its
        // journal left for the next start, with what stopped its removal; the state tells the
        // switch waiting, so the way it went is told.
        let left = ExpansionSwitched {
            tree: TreeName::On,
            renamed: true,
            status: job_left(Expansion::N64, "toggle swapping"),
            notices: vec![cleanup_left("journal/expansion-n64.json: in use")],
        };
        assert_eq!(
            switched_text(Expansion::N64, &left),
            "switched: n64 on\n\
             notice: io.failed (cleanupLeft): journal/expansion-n64.json: in use\n"
        );
        // The tree asked for standing already: nothing was renamed.
        let unchanged = ExpansionSwitched {
            tree: TreeName::On,
            renamed: false,
            status: status_of(Expansion::N64, ExpansionState::On),
            notices: Vec::new(),
        };
        assert_eq!(
            switched_text(Expansion::N64, &unchanged),
            "unchanged: n64 extracted\n"
        );
        let adopted = ExpansionRecorded {
            receipt: receipt(Expansion::N64, None, "manifests", &["manifest.json"]),
            notices: Vec::new(),
        };
        assert_eq!(
            adopted_text(Expansion::N64, &adopted),
            "adopted: n64 manifests\n"
        );
        // An adoption that stands, its journal left for the next start.
        let adopted_left = ExpansionRecorded {
            notices: vec![cleanup_left("stage-n64-AbC123xy: in use")],
            ..adopted.clone()
        };
        assert_eq!(
            adopted_text(Expansion::N64, &adopted_left),
            "adopted: n64 manifests\n\
             notice: io.failed (cleanupLeft): stage-n64-AbC123xy: in use\n"
        );
        assert_eq!(
            forgotten_text(Expansion::Dreamcast, &[]),
            "forgotten: dreamcast\n"
        );
        assert_eq!(
            forgotten_text(Expansion::N64, &[cleanup_left("forget swapping")]),
            "forgotten: n64\nnotice: io.failed (cleanupLeft): forget swapping\n"
        );
    }
}
