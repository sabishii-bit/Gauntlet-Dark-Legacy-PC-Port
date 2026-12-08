//! The headless program built with its test hooks, end to end: the variable that names the fault
//! point it kills itself at, refused before any mode runs when it names none, passed on to no
//! program a test starts without naming it there, and killing an update at the pass it names,
//! which a recovery then takes back; the release feed read from a loopback server in place of
//! GitHub's, trusting the tests' own key alone; and updates from such a feed's release, by the
//! installation's launcher copy and by a downloaded launcher outside it, each handing over to the
//! copy it put in place, beside a plan that takes the program's own file when the feed cannot be
//! read; a fresh install of a GameCube disc's image without a window, from the runtime the
//! program's own file carries, killed at each of the install's points and recovered as the next
//! start recovers it; the N64 expansion installed into such an installation from the tests' own
//! ROM, which such a build alone trusts, where the game's search finds it, its install and its
//! switch killed at each of their points and its removal at each of its moves, each recovered as
//! the next start recovers it; and a checksum list signed with the tests' own key, whose signature
//! the feed then takes as a release's.
#![cfg(feature = "test-hooks")]

mod common;
mod launchers;
mod outside_updates;
mod updates;

use std::collections::BTreeMap;
use std::ffi::OsStr;
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::process::{Command, Output};

use gdl_files::{Cancel, strip_verbatim};
use gdl_fixtures::{
    EntryState, InstallFixture, LoopbackServer, ReleaseRow, Reply, Request, RuntimeFiles, TarEntry,
    append_sections, backdate, expansion_rom, folder_names, icon_disc_receipt, icon_iso, page,
    sha256_hex, sign_with_test_key, snapshot, tar_gz, tree_entries,
};
use gdl_install::expansions::{
    EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, N64_JOURNAL, N64_STAGING_PREFIX,
    RECOVER_EXPANSION, REMOVE, TOGGLE,
};
use gdl_install::{
    BUILD_INFO, CHECK_DISC, CHECK_GAME, CHECK_INSTALLED, CLEANUP, COPY_DISC_FILES, COPY_LAUNCHER,
    DISC_FILES, FAULT_VARIABLE, FINISH_CLEANUP, GET_RUNTIME, JOURNAL_DIR, LAUNCH_SETTINGS,
    LOCK_FILE, PERSONALISE, PREPARE, PUBLISH, RECEIPT_FILE, RUNTIME_SECTION, SAVES_FOLDER,
    STATE_DIR, UPDATE_JOURNAL, VERSION_FILE, WINDOW_SECTION, installed_launcher_name,
    probe_game_version,
};
use gdl_release::{
    CheckedList, Feed, FeedConfig, Platform, REPOSITORY, ReleaseError, Version, checksums_asset,
    launcher_asset, linux_member, signature_asset,
};
use serde_json::Value;

use common::{PROGRAM, VERSION, inspect_json, run_to_end};
use launchers::{
    Launched, OLDER, installation, launcher_file, one_run_at_a_time, past_progress, this_platform,
    waited, write_launcher,
};
use outside_updates::{INSTALLED_COPY, launcher_keeping_the_game};
use updates::{
    BUNDLED_PHASES, RECOVERY_PHASES, assert_only_kept_state, outside_state, phases_of, receipt_of,
};

/// A release later than the program, which a downloaded launcher of the program's own release
/// updates an installation to.
const LATER: &str = "999.0.0";

/// An alpha release, as the feed holds ten, which the launcher passes over.
const ALPHA: &str = "4.0.0-alpha.3";

/// What a launcher copy that carries no runtime holds in its one section, where the window's
/// program goes.
const WINDOW_STAND_IN: &[u8] = b"the window's program";

/// What a release's launcher asset holds where the feed is only read: no launcher file at all,
/// which nothing downloads.
const UNREAD_LAUNCHER: &[u8] = b"a launcher file";

/// When the tests' signatures say they were made, as the release signing writes it.
const SIGNED_AT: &str = "timestamp:1764003600";

/// The status of the redirect GitHub answers a download with.
const FOUND: u16 = 302;

/// Where the loopback feed stores the files its downloads redirect to, under its base.
const STORAGE: &str = "assets/";

/// The header that names the API version a request asks GitHub for.
const API_VERSION_HEADER: &str = "x-github-api-version";

/// The header that names what a request accepts.
const ACCEPT_HEADER: &str = "accept";

/// What a request for a file accepts.
const FILE_ACCEPT: &str = "application/octet-stream";

/// The header that names the program that sends a request.
const USER_AGENT_HEADER: &str = "user-agent";

/// The header an authenticated request carries, which no request to the feed does.
const AUTHORIZATION_HEADER: &str = "authorization";

/// The phases an update from a feed's release goes through, in turn.
const RELEASE_PHASES: [&str; 7] = [
    "checkInstalled",
    "download",
    "verifyDownload",
    "stage",
    "checkGame",
    "swap",
    "cleanup",
];

/// The pass of a fault point the kill test ends an update at: its journal moved to swapping, before
/// the first move.
const SWAP_BEGUN: &str = "update.commit:1";

/// What starts the lines a hold writes as it begins and ends: a killed program's lock may stay
/// held for a moment after it ended, which a run that follows waits out.
const HOLD_LINES: [&str; 2] = ["hold: ", "resumed"];

/// The exit code of a program the fault variable ended at the pass it names.
const KILLED: i32 = 71;

/// The variable that makes a child of this test program run [`INHERITING_CHILD`]. Unset, as in a
/// run of the tests, that test does nothing.
const INHERITING: &str = "GDL_HOOKS_INHERITING_CHILD";

/// The test such a child runs alone.
const INHERITING_CHILD: &str = "a_child_runs_the_program_as_the_tests_run_it";

/// The disc image an install installs from, in the folder a test lays out the install's inputs in.
const IMAGE: &str = "game.iso";

/// The folder beside it that holds the launcher file an install runs, outside every installation.
const SOURCE: &str = "source";

/// The folder a test installs into, which the install makes, in the folder it lays the inputs out
/// in.
const GAME: &str = "game";

/// How many passes of the install's publish the kill test tries at most: more than an install of
/// the tests' runtime passes, so that an install still killed past them fails the test rather than
/// keep it going.
const MOST_PUBLISH_PASSES: u32 = 64;

/// The fault point a step of an expansion change's staging passes, by the name the fault variable
/// takes.
const EXPANSION_STAGE: &str = "expansion.stage";

/// The fault point an expansion change passes as its journal moves to swapping and to committed.
const EXPANSION_COMMIT: &str = "expansion.commit";

/// The fault point an expansion change passes as it puts a name in place.
const EXPANSION_PUBLISH: &str = "expansion.publish";

/// The fault point a step of an expansion change's cleanup passes.
const EXPANSION_CLEANUP: &str = "expansion.cleanup";

/// The fault point a step of taking an expansion change back passes.
const EXPANSION_ROLLBACK: &str = "expansion.rollback";

/// The fault point an expansion's removal passes as it moves a name out of the expansion's folder.
const EXPANSION_RETIRE: &str = "expansion.retire";

/// Every fault point an expansion change, or its recovery, passes.
const EXPANSION_POINTS: [&str; 6] = [
    EXPANSION_STAGE,
    EXPANSION_COMMIT,
    EXPANSION_PUBLISH,
    EXPANSION_CLEANUP,
    EXPANSION_ROLLBACK,
    EXPANSION_RETIRE,
];

/// The N64 expansion, as `--expansion` names it and as its folder in an installation is named.
const N64: &str = "n64";

/// The `--expansion` action that installs an expansion from a dump.
const ADD_ACTION: &str = "add";

/// The `--expansion` action that removes an expansion.
const REMOVE_ACTION: &str = "remove";

/// The `--expansion` action that switches an expansion off.
const OFF_ACTION: &str = "off";

/// The folder of an expansion's tree that holds its maps, where the game's search looks.
const LEVELS: &str = "levels";

/// The folder, outside every installation, that holds the dump the expansion tests install from.
const DUMPS: &str = "dumps";

/// The tests' own N64 ROM in that folder.
const N64_DUMP: &str = "legends.z64";

/// The folder an extraction of that ROM by the program writes its tree into, beside it.
const EXTRACTION: &str = "extraction";

/// The installation an install of the N64 expansion that nothing stops is made in, whose tree a
/// recovery that finishes an install must leave.
const REFERENCE: &str = "reference";

/// A save of the player's in an installation's save folder, which no change to an expansion
/// touches.
const SAVE: &str = "hero.json";

/// What that save holds.
const SAVE_BYTES: &[u8] = b"the player's";

/// The phases an install of the N64 expansion goes through, in turn; between the folder's check
/// and the publish, those of the extraction, as it names them: the cartridge read, its tree
/// unpacked, and what was written checked.
const N64_INSTALL_PHASES: [&str; 6] = [
    CHECK_INSTALLED.0,
    "readCartridge",
    "unpack",
    "check",
    PUBLISH.0,
    CLEANUP.0,
];

/// The phases a removal of an expansion goes through, in turn.
const REMOVAL_PHASES: [&str; 3] = [CHECK_INSTALLED.0, REMOVE.0, CLEANUP.0];

/// The phases a switch of an expansion goes through, in turn.
const SWITCH_PHASES: [&str; 2] = [CHECK_INSTALLED.0, TOGGLE.0];

/// How `--expansions` reports an expansion that is not installed.
const ABSENT: &str = "absent";

/// How it reports an expansion whose tree the game uses.
const ON: &str = "on";

/// How it reports an expansion switched off.
const OFF: &str = "off";

/// Every entry of an installation, as [`contents`] gives them.
type Contents = BTreeMap<String, Option<String>>;

/// What a program wrote to one of its streams, as text.
fn text(bytes: &[u8]) -> &str {
    std::str::from_utf8(bytes).unwrap()
}

/// The version `text` names.
fn version(text: &str) -> Version {
    Version::parse(text).unwrap_or_else(|error| panic!("{error}"))
}

/// Runs the program at `program` with `args`, and with [`FAULT_VARIABLE`] set to `fault` when one
/// is given, else unset, to its end.
fn run_program<A: AsRef<OsStr>>(program: &Path, fault: Option<&str>, args: &[A]) -> Output {
    let mut command = Command::new(program);
    command.args(args);
    match fault {
        Some(fault) => command.env(FAULT_VARIABLE, fault),
        None => command.env_remove(FAULT_VARIABLE),
    };
    run_to_end(command, program)
}

/// The tree of the installation at `root` outside its state folder once an update from
/// `before`, that tree as an installation of [`OLDER`]'s standard runtime for `platform`, to the
/// standard runtime of `to` left the game in place, its launcher copy holding `copy`: the files
/// that name the release changed, and the copy.
fn updated_tree(
    before: &BTreeMap<String, Option<String>>,
    platform: Platform,
    to: &str,
    copy: &[u8],
) -> BTreeMap<String, Option<String>> {
    let runtime = RuntimeFiles::standard(platform.as_str(), to);
    let version_file = runtime
        .files
        .iter()
        .find(|(name, _)| name == VERSION_FILE)
        .map(|(_, data)| sha256_hex(data))
        .expect("the runtime names its version");
    let mut expected = before.clone();
    expected.insert(VERSION_FILE.to_owned(), Some(version_file));
    expected.insert(
        BUILD_INFO.to_owned(),
        Some(sha256_hex(&runtime.build_info_bytes())),
    );
    expected.insert(
        installed_launcher_name(platform).to_owned(),
        Some(sha256_hex(copy)),
    );
    expected
}

/// What a release's launcher asset for `platform` holds when its launcher file is `launcher`: the
/// file itself on Windows, and on Linux an archive of the one member that is the file.
fn launcher_asset_bytes(platform: Platform, release: &Version, launcher: &[u8]) -> Vec<u8> {
    match platform {
        Platform::WindowsX64 => launcher.to_vec(),
        Platform::LinuxX64 => tar_gz(&[TarEntry::File {
            name: &linux_member(release),
            data: launcher,
        }]),
    }
}

/// A release of the new line as a feed lists it, and what each of its files holds.
struct Published {
    /// The release's row, its launcher asset, its checksum list and any signature in that order.
    row: ReleaseRow,
    /// What each of those files holds, in the same order.
    files: Vec<Vec<u8>>,
}

/// A release feed served from a loopback server, as GitHub serves its releases list and their
/// downloads: each download answered with a redirect to where its file is stored.
struct LoopbackFeed {
    /// The server.
    server: LoopbackServer,
}

impl LoopbackFeed {
    /// A feed that serves nothing yet: every request is answered 404.
    fn start() -> LoopbackFeed {
        LoopbackFeed {
            server: LoopbackServer::start().unwrap(),
        }
    }

    /// The feed's base, which `--feed` names.
    fn base(&self) -> String {
        self.server.base()
    }

    /// The release `release` for `platform` whose launcher asset holds `launcher`, its checksum
    /// list signed by the tests' own key as the release signing signs one when `signed`, as the
    /// feed lists it.
    fn release(
        &self,
        release: &str,
        platform: Platform,
        launcher: &[u8],
        signed: bool,
    ) -> Published {
        let base = self.base();
        let unsigned = ReleaseRow::new_line(&base, release, platform.as_str(), launcher, None);
        let list = unsigned.checksum_list();
        if !signed {
            return Published {
                row: unsigned,
                files: vec![launcher.to_vec(), list],
            };
        }
        let list_name = checksums_asset(&version(release), platform);
        let comment = format!("{SIGNED_AT}\tfile:{list_name}\tversion:{release}");
        let signature = sign_with_test_key(&list, &comment).into_bytes();
        let row = ReleaseRow::new_line(
            &base,
            release,
            platform.as_str(),
            launcher,
            Some(&signature),
        );
        Published {
            row,
            files: vec![launcher.to_vec(), list, signature],
        }
    }

    /// Serves `releases`, then an alpha release, as the list's one page, and every file of each,
    /// its download redirected to where the file is stored.
    fn publish(&self, releases: &[&Published]) {
        let mut rows: Vec<ReleaseRow> =
            releases.iter().map(|release| release.row.clone()).collect();
        rows.push(ReleaseRow::alpha(ALPHA));
        self.server.route(&page_target(), Reply::ok(page(&rows)));
        let base = self.base();
        for release in releases {
            assert_eq!(release.row.assets.len(), release.files.len());
            for (asset, bytes) in release.row.assets.iter().zip(&release.files) {
                let url = asset.url.as_str().expect("a download URL");
                let target = url
                    .strip_prefix(base.trim_end_matches('/'))
                    .unwrap_or_else(|| panic!("{url} is not served from {base}"));
                let stored = format!("{STORAGE}{}", asset.name);
                let to_storage = Reply::redirect(FOUND, &format!("{base}{stored}"));
                self.server.route(target, to_storage);
                self.server
                    .route(&format!("/{stored}"), Reply::ok(bytes.clone()));
            }
        }
    }

    /// Every request the feed has read, in turn.
    fn requests(&self) -> Vec<Request> {
        self.server.requests()
    }
}

/// The target of the releases list's first page, as the feed asks for it.
fn page_target() -> String {
    format!("/repos/{REPOSITORY}/releases?per_page=100&page=1")
}

/// The value of the header `name` that `request` carries, its name's letter case aside.
fn header<'a>(request: &'a Request, name: &str) -> Option<&'a str> {
    request
        .headers
        .iter()
        .find(|(header, _)| header.eq_ignore_ascii_case(name))
        .map(|(_, value)| value.as_str())
}

/// Checks that every request `feed` read was sent as the launcher sends one: as the program of
/// [`VERSION`], with no credentials, the API's version asked for on the list's page alone, and a
/// file's bytes accepted for every other request.
#[track_caller]
fn assert_sent_as_the_launcher_sends(feed: &LoopbackFeed) {
    let agent = format!("GauntletDarkLegacy-Launcher/{VERSION}");
    for request in feed.requests() {
        assert_eq!(request.method, "GET", "{request:?}");
        assert_eq!(
            header(&request, USER_AGENT_HEADER),
            Some(agent.as_str()),
            "{request:?}"
        );
        assert_eq!(header(&request, AUTHORIZATION_HEADER), None, "{request:?}");
        let to_the_api = request.target == page_target();
        assert_eq!(
            header(&request, API_VERSION_HEADER).is_some(),
            to_the_api,
            "{request:?}"
        );
        if !to_the_api {
            assert_eq!(
                header(&request, ACCEPT_HEADER),
                Some(FILE_ACCEPT),
                "{request:?}"
            );
        }
    }
}

#[test]
fn a_fault_variable_that_names_no_pass_is_refused() {
    let program = Path::new(PROGRAM);
    // A point no job passes, no pass, nought, a count that is no decimal, another letter case, and
    // a value that would begin a line of its own, which the refusal writes as its escape.
    for (value, shown) in [
        ("nowhere:1", "nowhere:1"),
        ("update.move", "update.move"),
        ("update.move:0", "update.move:0"),
        ("update.move:x", "update.move:x"),
        ("Update.Move:1", "Update.Move:1"),
        (
            "update.move:1\nphase: stage",
            "update.move:1\\nphase: stage",
        ),
    ] {
        let output = run_program(program, Some(value), &["--version"]);
        assert_eq!(output.status.code(), Some(2), "{value:?}: {output:?}");
        assert_eq!(
            text(&output.stderr),
            format!("error: GDL_LAUNCHER_FAULT names no fault point and pass: {shown}\n"),
            "{value:?}"
        );
        assert_eq!(text(&output.stdout), "", "{value:?}");
    }
    // Arguments that ask for a mode in a form it does not take are refused for the variable
    // first, and as misuse only once the variable names a pass.
    let misused = ["--check-feed", "extra"];
    let output = run_program(program, Some("nowhere:1"), &misused);
    assert_eq!(output.status.code(), Some(2), "{output:?}");
    assert_eq!(
        text(&output.stderr),
        "error: GDL_LAUNCHER_FAULT names no fault point and pass: nowhere:1\n",
        "{output:?}"
    );
    assert_eq!(text(&output.stdout), "", "{output:?}");
    let output = run_program(program, Some("update.move:3"), &misused);
    assert_eq!(output.status.code(), Some(2), "{output:?}");
    assert!(text(&output.stderr).starts_with("usage: "), "{output:?}");
    assert_eq!(text(&output.stdout), "", "{output:?}");
    // Unset, empty, or naming a pass a mode never reaches, the variable lets the mode run.
    for value in [
        None,
        Some(""),
        Some("update.move:3"),
        Some("launcher.replace:1"),
    ] {
        let output = run_program(program, value, &["--version"]);
        assert_eq!(output.status.code(), Some(0), "{value:?}: {output:?}");
        assert_eq!(text(&output.stdout), format!("{VERSION}\n"), "{value:?}");
        assert_eq!(text(&output.stderr), "", "{value:?}");
    }
}

/// The child's part of [`a_fault_named_where_the_tests_run_reaches_no_program_they_start`], which
/// does nothing unless [`INHERITING`] is set: it runs the program both ways the tests run it, to
/// its end and as a launcher run is read, each of which must end as it does with no fault named.
#[test]
fn a_child_runs_the_program_as_the_tests_run_it() {
    if std::env::var_os(INHERITING).is_none() {
        return;
    }
    let dir = tempfile::tempdir().unwrap();
    inspect_json(dir.path());
    let finished = Launched::start(Path::new(PROGRAM), &["--version"]).finish();
    assert!(finished.status.success(), "{finished:?}");
    assert_eq!(finished.out, format!("{VERSION}\n"), "{finished:?}");
}

/// A fault named in the environment the tests run in, as one left exported in a shell, reaches no
/// program they start without naming one: neither one run to its end nor a launcher run read as it
/// comes.
#[test]
fn a_fault_named_where_the_tests_run_reaches_no_program_they_start() {
    let this = std::env::current_exe().unwrap();
    let mut command = Command::new(&this);
    command
        .args(["--exact", INHERITING_CHILD, "--test-threads", "1"])
        .env(INHERITING, "1")
        .env(FAULT_VARIABLE, "nowhere:1");
    let output = run_to_end(command, &this);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert!(
        text(&output.stdout).contains("test result: ok. 1 passed"),
        "{output:?}"
    );
}

#[test]
fn a_named_fault_kills_an_update_there_and_a_recovery_takes_it_back() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let fixture = installation(dir.path(), platform, INSTALLED_COPY);
    let root = fixture.root.as_path();
    let before = outside_state(root);
    let receipt = fs::read(root.join(STATE_DIR).join(RECEIPT_FILE)).unwrap();
    // A launcher file of the program's own release, outside the installation, which hands nothing
    // over.
    let launcher = dir
        .path()
        .join("elsewhere")
        .join(installed_launcher_name(platform));
    write_launcher(&launcher, &launcher_keeping_the_game(platform, VERSION));

    // The update ends itself as its journal moves to swapping, before its first move.
    let args = [
        OsStr::new("--update"),
        root.as_os_str(),
        OsStr::new("--yes"),
        OsStr::new("--offline"),
    ];
    let killed = run_program(&launcher, Some(SWAP_BEGUN), &args);
    assert_eq!(killed.status.code(), Some(KILLED), "{killed:?}");
    // The kill ends the job's thread while lines it sent may still wait to be written, so the
    // phases written are those an update goes through, in turn, up to the swap at most, but may
    // stop short of it: the journal tells where the kill came.
    let through_swap = BUNDLED_PHASES
        .iter()
        .position(|phase| *phase == "swap")
        .unwrap();
    assert!(
        BUNDLED_PHASES[..=through_swap].starts_with(&phases_of(text(&killed.stdout))),
        "{killed:?}"
    );
    let journal = root.join(STATE_DIR).join(JOURNAL_DIR).join(UPDATE_JOURNAL);
    let journal: Value = serde_json::from_slice(&fs::read(journal).unwrap()).unwrap();
    assert_eq!(journal["phase"], "swapping", "{journal}");

    // The next start's recovery takes it back: the installation as it was before.
    let recovered = run_program(
        &launcher,
        None,
        &[OsStr::new("--recover"), root.as_os_str()],
    );
    assert_eq!(recovered.status.code(), Some(0), "{recovered:?}");
    assert_eq!(text(&recovered.stderr), "", "{recovered:?}");
    let out = text(&recovered.stdout);
    assert_eq!(phases_of(out), RECOVERY_PHASES, "{recovered:?}");
    let lines: Vec<&str> = past_progress(out)
        .into_iter()
        .filter(|line| !HOLD_LINES.iter().any(|start| line.starts_with(start)))
        .collect();
    assert_eq!(
        lines,
        [
            "install: nothing",
            "update: rolledBack",
            "n64: nothing",
            "dreamcast: nothing"
        ],
        "{recovered:?}"
    );
    assert!(outside_state(root) == before, "the tree is not as it was");
    assert_eq!(
        fs::read(root.join(STATE_DIR).join(RECEIPT_FILE)).unwrap(),
        receipt
    );
    assert_only_kept_state(root);
}

#[test]
fn check_feed_reads_a_loopback_feed() {
    let Some(platform) = this_platform() else {
        return;
    };
    let feed = LoopbackFeed::start();
    let base = feed.base();
    let signed = feed.release(VERSION, platform, UNREAD_LAUNCHER, true);
    feed.publish(&[&signed]);

    // The release of the program's own version, the alpha release passed over; nothing is
    // downloaded.
    let output = run_program(
        Path::new(PROGRAM),
        None,
        &["--check-feed", "--feed", base.as_str()],
    );
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stderr), "", "{output:?}");
    let release = version(VERSION);
    let asset = |index: usize, name: String| {
        let bytes = &signed.files[index];
        format!("{name} {} {}", bytes.len(), sha256_hex(bytes))
    };
    let expected = [
        format!("platform: {}", platform.as_str()),
        format!("running: {VERSION}"),
        "releases: 2".to_owned(),
        "passedOver: 1".to_owned(),
        format!("newest: {VERSION}"),
        "newer: no".to_owned(),
        format!("launcher: {}", asset(0, launcher_asset(&release, platform))),
        format!(
            "checksums: {}",
            asset(1, checksums_asset(&release, platform))
        ),
        format!(
            "signature: {}",
            asset(2, signature_asset(&release, platform))
        ),
    ];
    assert_eq!(text(&output.stdout).lines().collect::<Vec<_>>(), expected);
    let targets: Vec<String> = feed
        .requests()
        .into_iter()
        .map(|request| request.target)
        .collect();
    assert_eq!(targets, [page_target()]);
    assert_sent_as_the_launcher_sends(&feed);

    // The build trusts the tests' own key, so a release without a signature is refused.
    let unsigned = feed.release(VERSION, platform, UNREAD_LAUNCHER, false);
    feed.publish(&[&unsigned]);
    let output = run_program(
        Path::new(PROGRAM),
        None,
        &["--check-feed", "--feed", base.as_str()],
    );
    assert_eq!(output.status.code(), Some(1), "{output:?}");
    assert_eq!(
        text(&output.stderr),
        format!(
            "error: release.incomplete (incomplete): Release asset is incomplete or lacks its \
             GitHub SHA-256 digest: {}\n",
            signature_asset(&release, platform)
        )
    );
    assert_eq!(text(&output.stdout), "", "{output:?}");
}

#[test]
fn an_update_from_a_loopback_feed_brings_its_release() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    // The installation's launcher copy is the program with no runtime of its own, so that the
    // feed's release of the program's own version is newer than anything the copy carries.
    let mut copy = fs::read(PROGRAM).unwrap();
    append_sections(&mut copy, &[(WINDOW_SECTION, WINDOW_STAND_IN)], 0);
    let fixture = installation(dir.path(), platform, &copy);
    let root = fixture.root.as_path();
    let before = outside_state(root);
    let release = version(VERSION);
    let launcher = launcher_keeping_the_game(platform, VERSION);
    let feed = LoopbackFeed::start();
    let published = feed.release(
        VERSION,
        platform,
        &launcher_asset_bytes(platform, &release, &launcher),
        true,
    );
    feed.publish(&[&published]);

    // The installed copy updates its installation from the feed's release, then hands over to the
    // copy that release put in place.
    let base = feed.base();
    let args = [
        OsStr::new("--update"),
        root.as_os_str(),
        OsStr::new("--yes"),
        OsStr::new("--feed"),
        OsStr::new(&base),
    ];
    let mut run = Launched::start(&root.join(installed_launcher_name(platform)), &args);
    let finished = run.finish();
    assert!(finished.status.success(), "{finished:#?}");
    assert_eq!(finished.err, "", "{finished:#?}");
    assert_eq!(phases_of(&finished.out), RELEASE_PHASES, "{finished:#?}");
    let handed_over = finished.handed_over.expect("the update handed over");
    assert_ne!(handed_over, run.pid());
    let lines = past_progress(&finished.out);
    let [updated, probed, retired, handed, previous, swept] = lines[..] else {
        panic!("{finished:#?}");
    };
    assert_eq!(updated, format!("updated: {OLDER} -> {VERSION} (feed)"));
    assert_eq!(probed, "probed: notStaged");
    assert_eq!(handed, format!("handedOver: {handed_over}"));
    assert!(waited(previous).is_some(), "{previous:?}");
    // On Windows the installed copy could not be removed while it ran the update, and the new copy
    // removed it once the old one exited; Linux removes a running program's file.
    if platform == Platform::WindowsX64 {
        assert!(retired.starts_with("retired: left "), "{retired:?}");
        assert_eq!(swept, "retired: removed 1, kept 0");
    } else {
        assert_eq!(retired, "retired: removed");
        assert_eq!(swept, "retired: removed 0, kept 0");
    }

    // The release's files in place, its launcher file the installation's copy, and nothing the
    // update downloaded, staged or moved aside left.
    assert!(
        outside_state(root) == updated_tree(&before, platform, VERSION, &launcher),
        "the tree is not the release's"
    );
    let receipt = receipt_of(root);
    assert_eq!(receipt["version"], VERSION);
    assert_eq!(receipt["launcher"]["sha256"], sha256_hex(&launcher));
    assert_only_kept_state(root);
    let report = inspect_json(root);
    assert_eq!(report["state"], "installed", "{report}");
    assert_eq!(report["installation"]["version"], VERSION, "{report}");

    // The list's one page, then the release's checksum list, its signature and its launcher file,
    // each through the redirect a download answers.
    let targets: Vec<String> = feed
        .requests()
        .into_iter()
        .map(|request| request.target)
        .collect();
    let mut downloads: Vec<String> = published
        .row
        .assets
        .iter()
        .flat_map(|asset| {
            let url = asset.url.as_str().expect("a download URL");
            let target = url.strip_prefix(base.trim_end_matches('/')).unwrap();
            [target.to_owned(), format!("/{STORAGE}{}", asset.name)]
        })
        .collect();
    assert_eq!(targets.first(), Some(&page_target()), "{targets:#?}");
    let mut fetched = targets[1..].to_vec();
    fetched.sort();
    downloads.sort();
    assert_eq!(fetched, downloads);
    assert_sent_as_the_launcher_sends(&feed);
}

#[test]
fn a_downloaded_launcher_that_updates_the_installation_hands_over_to_the_new_copy() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let fixture = installation(dir.path(), platform, INSTALLED_COPY);
    let root = fixture.root.as_path();
    let before = outside_state(root);
    // The launcher file a player downloaded, of the program's own release, outside the
    // installation, under the name the release gives it.
    let downloaded_name = match platform {
        Platform::WindowsX64 => launcher_asset(&version(VERSION), platform),
        Platform::LinuxX64 => linux_member(&version(VERSION)),
    };
    let downloaded = dir.path().join("downloads").join(downloaded_name);
    let downloaded_bytes = launcher_keeping_the_game(platform, VERSION);
    write_launcher(&downloaded, &downloaded_bytes);
    // The feed's release is later than that file.
    let later = version(LATER);
    let launcher = launcher_keeping_the_game(platform, LATER);
    let feed = LoopbackFeed::start();
    let published = feed.release(
        LATER,
        platform,
        &launcher_asset_bytes(platform, &later, &launcher),
        true,
    );
    feed.publish(&[&published]);

    // The downloaded file updates the installation from the feed's release, after which it is
    // older than the installation, and so hands over to the copy that release put in place.
    let base = feed.base();
    let args = [
        OsStr::new("--update"),
        root.as_os_str(),
        OsStr::new("--yes"),
        OsStr::new("--feed"),
        OsStr::new(&base),
    ];
    let mut run = Launched::start(&downloaded, &args);
    let finished = run.finish();
    assert!(finished.status.success(), "{finished:#?}");
    assert_eq!(phases_of(&finished.out), RELEASE_PHASES, "{finished:#?}");
    let handed_over = finished.handed_over.expect("the update handed over");
    assert_ne!(handed_over, run.pid());
    let lines = past_progress(&finished.out);
    let [updated, probed, retired, handed, previous] = lines[..] else {
        panic!("{finished:#?}");
    };
    assert_eq!(updated, format!("updated: {OLDER} -> {LATER} (feed)"));
    assert_eq!(probed, "probed: notStaged");
    // No launcher ran from the copy installed before, so the update removed it.
    assert_eq!(retired, "retired: removed");
    assert_eq!(handed, format!("handedOver: {handed_over}"));
    // The new copy waited for the downloaded file to exit. The one program these tests have is
    // the copy the release put in place, and it is of an earlier release than the one it carries:
    // so, as every launcher older than an installation refuses to change it, it then refuses to
    // sweep the installation's retired copies, of which the update left none. A real release's
    // copy is of that release.
    assert!(waited(previous).is_some(), "{previous:?}");
    assert_eq!(
        finished.err,
        format!(
            "error: launcher.older (olderLauncher): This launcher file ({VERSION}) is older than \
             the installation ({LATER})\n"
        ),
        "{finished:#?}"
    );

    // The release's files in place and its launcher file the installation's copy; the file the
    // player ran is as it was.
    assert!(
        outside_state(root) == updated_tree(&before, platform, LATER, &launcher),
        "the tree is not the release's"
    );
    assert_eq!(receipt_of(root)["version"], LATER);
    assert_only_kept_state(root);
    assert!(
        fs::read(&downloaded).unwrap() == downloaded_bytes,
        "the downloaded file changed"
    );
    assert_sent_as_the_launcher_sends(&feed);
}

#[test]
fn a_plan_whose_feed_cannot_be_read_comes_from_the_programs_own_file() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let fixture = installation(dir.path(), platform, INSTALLED_COPY);
    let root = fixture.root.as_path();
    let before = tree_entries(root);
    let launcher = dir
        .path()
        .join("elsewhere")
        .join(installed_launcher_name(platform));
    let (_, file) = launcher_file(platform, VERSION);
    write_launcher(&launcher, &file);
    // A feed that serves nothing, whose list's page is not found.
    let feed = LoopbackFeed::start();
    let base = feed.base();

    // The plan tells why the feed could not be read, then plans the update from the program's own
    // file, which brings a newer release and a new game, changing nothing.
    let args = [
        OsStr::new("--update"),
        root.as_os_str(),
        OsStr::new("--feed"),
        OsStr::new(&base),
    ];
    let output = run_program(&launcher, None, &args);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stderr), "", "{output:?}");
    let list = format!("{}{}", base.trim_end_matches('/'), page_target());
    let expected = [
        format!("feed: net.failed (status): GitHub answered HTTP 404 for {list}"),
        format!("plan: {OLDER} -> {VERSION} (bundled)"),
        format!("plan: replace {VERSION_FILE}"),
        format!("plan: replace {BUILD_INFO}"),
        format!("plan: replace {}", platform.executable()),
    ];
    assert_eq!(text(&output.stdout).lines().collect::<Vec<_>>(), expected);
    assert!(
        tree_entries(root) == before,
        "the plan changed the installation"
    );
    let targets: Vec<String> = feed
        .requests()
        .into_iter()
        .map(|request| request.target)
        .collect();
    assert_eq!(targets, [page_target()]);
}

/// What an install without a window installs from, in a folder of the test's outside every
/// installation: the icon disc's image, and a launcher file of the program's own carrying the
/// standard runtime of the program's release, with a game that answers the game's version probe.
struct InstallInputs {
    /// The disc image.
    image: PathBuf,
    /// The launcher file, which the install runs.
    launcher: PathBuf,
    /// The runtime it carries.
    runtime: RuntimeFiles,
    /// Its bytes.
    bytes: Vec<u8>,
}

impl InstallInputs {
    /// The inputs of an install for `platform`, written into `dir`, the runtime's executable
    /// holding `game`. The executable is stored in the runtime's archive rather than deflated, so
    /// that a program's megabytes build fast; the release record names its bytes.
    fn new(dir: &Path, platform: Platform, game: &[u8]) -> InstallInputs {
        let image = dir.join(IMAGE);
        fs::write(&image, icon_iso()).unwrap();
        let mut runtime = RuntimeFiles::standard(platform.as_str(), VERSION);
        let zip = runtime.zip_with_program(game);
        let mut bytes = fs::read(PROGRAM).unwrap();
        append_sections(&mut bytes, &[(RUNTIME_SECTION, &zip)], 0);
        let launcher = dir.join(SOURCE).join(installed_launcher_name(platform));
        write_launcher(&launcher, &bytes);
        InstallInputs {
            image,
            launcher,
            runtime,
            bytes,
        }
    }

    /// Runs the launcher file's install of the image into `destination`, killed at the pass
    /// `fault` names when one is given, to its end.
    fn install(&self, destination: &Path, fault: Option<&str>) -> Output {
        let args = [
            OsStr::new("--install"),
            self.image.as_os_str(),
            destination.as_os_str(),
        ];
        run_program(&self.launcher, fault, &args)
    }

    /// Runs the launcher file's recovery of the folder `destination`, as the next start runs one,
    /// to its end.
    fn recover(&self, destination: &Path) -> Output {
        let args = [OsStr::new("--recover"), destination.as_os_str()];
        run_program(&self.launcher, None, &args)
    }

    /// Checks that the image and the launcher file are as the test wrote them: an install only
    /// reads them.
    #[track_caller]
    fn assert_untouched(&self) {
        assert!(
            fs::read(&self.image).unwrap() == icon_iso(),
            "the image changed"
        );
        assert!(
            fs::read(&self.launcher).unwrap() == self.bytes,
            "the launcher file changed"
        );
    }
}

/// The phases an install for `platform` goes through, in turn: on Windows the disc's icon is set
/// into the executable, a phase of its own.
fn install_phases(platform: Platform) -> Vec<&'static str> {
    let mut phases = vec![CHECK_DISC, PREPARE, GET_RUNTIME, COPY_DISC_FILES];
    if platform == Platform::WindowsX64 {
        phases.push(PERSONALISE);
    }
    phases.extend([COPY_LAUNCHER, CHECK_GAME, PUBLISH]);
    phases.iter().map(|phase| phase.0).collect()
}

/// The line an install into `destination` that stands ends with.
fn installed_line(destination: &Path) -> String {
    format!("installed: {VERSION} into {}", destination.display())
}

/// The game the kill test's installs carry for `platform`: on Windows the program, since an install
/// sets the disc's icon into the executable, which only a program takes; on Linux a script that
/// answers the game's version probe as the program does, so that each of the test's many installs
/// copies and hashes a few bytes for the game rather than the program's megabytes.
fn kill_test_game(platform: Platform) -> Vec<u8> {
    match platform {
        Platform::WindowsX64 => fs::read(PROGRAM).unwrap(),
        Platform::LinuxX64 => format!("#!/bin/sh\necho {VERSION}\n").into_bytes(),
    }
}

/// What a recovery of an install a kill cut short leaves of the folder the install made.
#[derive(Clone, Copy, Debug)]
enum Left {
    /// The folder, empty: the state folder was given up before a journal said who made the folder.
    Empty,
    /// Nothing: the install was taken back with the folder it made.
    Nothing,
    /// The installation an install nothing stops leaves.
    Whole,
}

/// Checks that the install of `inputs` into the new folder `destination`, which the pass `fault`
/// names ended as `killed` tells, was killed there and left a job to recover; then recovers the
/// folder as the next start does, and checks that the recovery reports `outcome` for the install
/// and nothing for an update, and leaves `left`, `whole` being what an install nothing stops
/// leaves.
#[track_caller]
fn assert_killed_and_recovered(
    inputs: &InstallInputs,
    destination: &Path,
    (fault, killed): (&str, &Output),
    (outcome, left): (&str, Left),
    whole: &BTreeMap<String, Option<String>>,
) {
    assert_eq!(killed.status.code(), Some(KILLED), "{fault}: {killed:?}");
    assert_eq!(text(&killed.stderr), "", "{fault}: {killed:?}");
    assert!(
        !text(&killed.stdout).contains("installed: "),
        "{fault}: {killed:?}"
    );
    let report = inspect_json(destination);
    assert_eq!(report["state"], "pending", "{fault}: {report}");

    let recovered = inputs.recover(destination);
    assert_eq!(recovered.status.code(), Some(0), "{fault}: {recovered:?}");
    assert_eq!(text(&recovered.stderr), "", "{fault}: {recovered:?}");
    let lines: Vec<&str> = past_progress(text(&recovered.stdout))
        .into_iter()
        .filter(|line| !HOLD_LINES.iter().any(|start| line.starts_with(start)))
        .collect();
    assert_eq!(
        lines,
        [
            format!("install: {outcome}").as_str(),
            "update: nothing",
            "n64: nothing",
            "dreamcast: nothing"
        ],
        "{fault}: {recovered:?}"
    );
    match left {
        Left::Empty => {
            let names = folder_names(destination).unwrap();
            assert!(names.is_empty(), "{fault}: {names:?}");
        }
        Left::Nothing => assert!(!destination.exists(), "{fault}: the folder is left"),
        Left::Whole => {
            assert!(
                tree_entries(destination) == *whole,
                "{fault}: the tree is not an install's"
            );
            let report = inspect_json(destination);
            assert_eq!(report["state"], "installed", "{fault}: {report}");
        }
    }
}

#[test]
fn install_installs_the_image_with_this_file() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let inputs = InstallInputs::new(dir.path(), platform, &fs::read(PROGRAM).unwrap());
    let destination = dir.path().join(GAME);

    // The install's phases in turn, then the release it installed and where.
    let output = inputs.install(&destination, None);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stderr), "", "{output:?}");
    let out = text(&output.stdout);
    assert_eq!(phases_of(out), install_phases(platform), "{output:?}");
    assert_eq!(past_progress(out), [installed_line(&destination)]);

    // The installation stands, of the program's release, its launcher copy this file and its
    // receipt the one an install of the disc writes; the state folder holds what an installation
    // keeps once its jobs are done.
    let report = inspect_json(&destination);
    assert_eq!(report["state"], "installed", "{report}");
    assert_eq!(report["journals"], Value::Array(Vec::new()), "{report}");
    assert_eq!(report["installation"]["version"], VERSION, "{report}");
    assert_eq!(report["installation"]["relation"], "same", "{report}");
    let copy = fs::read(destination.join(installed_launcher_name(platform))).unwrap();
    assert!(copy == inputs.bytes, "the launcher copy is not this file");
    drop(copy);
    let executable = destination.join(platform.executable());
    let state = destination.join(STATE_DIR);
    assert_eq!(
        fs::read_to_string(state.join(RECEIPT_FILE)).unwrap(),
        icon_disc_receipt(
            &inputs.runtime,
            &inputs.bytes,
            &fs::read(&executable).unwrap()
        )
    );
    assert_eq!(
        folder_names(&state).unwrap(),
        [
            DISC_FILES,
            JOURNAL_DIR,
            LAUNCH_SETTINGS,
            LOCK_FILE,
            RECEIPT_FILE
        ]
    );
    assert!(folder_names(&state.join(JOURNAL_DIR)).unwrap().is_empty());

    // The installed game answers with the release's version, and the inputs are as they were.
    let probe = probe_game_version(&executable).unwrap();
    assert!(probe.succeeded(), "{probe:?}");
    assert_eq!(probe.first_line.as_deref(), Some(VERSION), "{probe:?}");
    inputs.assert_untouched();
}

#[test]
fn an_install_killed_at_each_install_point_recovers() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let inputs = InstallInputs::new(dir.path(), platform, &kill_test_game(platform));
    // What an install nothing stops leaves, which a finished recovery must leave too: its game
    // answered the probe, so the install met nothing to tell.
    let reference = dir.path().join(GAME);
    let output = inputs.install(&reference, None);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    let out = text(&output.stdout);
    assert_eq!(
        past_progress(out),
        [installed_line(&reference)],
        "{output:?}"
    );
    let whole = tree_entries(&reference);

    // The first pass of each point: the state folder made, given up and left empty with nothing
    // to say who made the folder; the runtime staged, taken back; the journal committed before the
    // staging went, cleaned up.
    for (fault, recovered) in [
        ("install.prepare:1", ("abandonedRemoved", Left::Empty)),
        ("install.stage:1", ("rolledBack", Left::Nothing)),
        ("install.cleanup:1", ("cleanedUp", Left::Whole)),
    ] {
        let destination = dir.path().join(fault.replace([':', '.'], "-"));
        let killed = inputs.install(&destination, Some(fault));
        assert_killed_and_recovered(&inputs, &destination, (fault, &killed), recovered, &whole);
    }

    // Every pass of the publish, until the install runs past the last: the journal moved to
    // publishing, each root put in place, every root recorded and the receipt written, each
    // finished by the recovery.
    let mut at = 1;
    loop {
        let fault = format!("install.publish:{at}");
        let destination = dir.path().join(format!("publish-{at}"));
        let ran = inputs.install(&destination, Some(&fault));
        if ran.status.code() == Some(0) {
            let out = text(&ran.stdout);
            assert_eq!(
                past_progress(out),
                [installed_line(&destination)],
                "{fault}"
            );
            assert!(
                tree_entries(&destination) == whole,
                "{fault}: the tree is not an install's"
            );
            break;
        }
        let finished = ("finished", Left::Whole);
        assert_killed_and_recovered(&inputs, &destination, (&fault, &ran), finished, &whole);
        at += 1;
        assert!(
            at <= MOST_PUBLISH_PASSES,
            "the publish never ran to its end"
        );
    }
    // At least the journal, a root, the roots recorded and the receipt.
    assert!(at > 4, "the publish passed {} times", at - 1);
    inputs.assert_untouched();
}

#[test]
fn the_fault_variable_names_the_expansion_points() {
    let program = Path::new(PROGRAM);
    // The first pass of each point an expansion change or its recovery passes is one the program
    // can kill itself at, and a mode that passes none runs.
    for point in EXPANSION_POINTS {
        let value = format!("{point}:1");
        let output = run_program(program, Some(&value), &["--version"]);
        assert_eq!(output.status.code(), Some(0), "{value}: {output:?}");
        assert_eq!(text(&output.stdout), format!("{VERSION}\n"), "{value}");
        assert_eq!(text(&output.stderr), "", "{value}");
    }
    // A point of an expansion no change passes, a pass of nought, and another letter case are
    // refused before any mode runs.
    for value in [
        "expansion.nowhere:1",
        "expansion.publish:0",
        "Expansion.Publish:1",
    ] {
        let output = run_program(program, Some(value), &["--version"]);
        assert_eq!(output.status.code(), Some(2), "{value}: {output:?}");
        assert_eq!(
            text(&output.stderr),
            format!("error: GDL_LAUNCHER_FAULT names no fault point and pass: {value}\n"),
            "{value}"
        );
        assert_eq!(text(&output.stdout), "", "{value}");
    }
}

/// The lines of a run's output but those that tell its job's progress and its holds: what it
/// reports once its job is done.
fn results(out: &str) -> Vec<&str> {
    past_progress(out)
        .into_iter()
        .filter(|line| !HOLD_LINES.iter().any(|start| line.starts_with(start)))
        .collect()
}

/// Writes the tests' own N64 ROM, which a build with the test hooks alone trusts, into a folder of
/// `dir`'s own outside every installation, and gives its path.
fn n64_dump(dir: &Path) -> PathBuf {
    let dumps = dir.join(DUMPS);
    fs::create_dir_all(&dumps).unwrap();
    let dump = dumps.join(N64_DUMP);
    fs::write(&dump, expansion_rom().bytes).unwrap();
    dump
}

/// An installation of the program's own release for `platform`, as the launcher leaves one, in the
/// folder `name` of `dir`, with a save of the player's in its save folder.
fn expansion_base(dir: &Path, name: &str, platform: Platform) -> PathBuf {
    let runtime = RuntimeFiles::standard(platform.as_str(), VERSION);
    let root = InstallFixture::write(&dir.join(name), runtime)
        .unwrap()
        .root;
    fs::write(root.join(SAVES_FOLDER).join(SAVE), SAVE_BYTES).unwrap();
    root
}

/// Makes the change the words `action` ask of the N64 expansion in the installation at `root`,
/// through the program at `program`, killed at the pass `fault` names when one is given, to its
/// end.
fn change_n64(program: &Path, root: &Path, action: &[&OsStr], fault: Option<&str>) -> Output {
    let mut args = vec![OsStr::new("--expansion"), OsStr::new(N64), root.as_os_str()];
    args.extend_from_slice(action);
    args.push(OsStr::new("--yes"));
    run_program(program, fault, &args)
}

/// What an install of the N64 expansion that stands reports once it is done.
fn n64_installed() -> [String; 2] {
    [
        format!("installed: {N64} {ADD_ACTION} {EXTRACTED}"),
        "verified: cartridge".to_owned(),
    ]
}

/// Installs the N64 expansion from the dump at `dump` into the installation at `root` through the
/// program, nothing stopping it, and checks that it stands.
#[track_caller]
fn install_n64(root: &Path, dump: &Path) {
    let add = [OsStr::new(ADD_ACTION), dump.as_os_str()];
    let output = change_n64(Path::new(PROGRAM), root, &add, None);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stderr), "", "{output:?}");
    assert_eq!(results(text(&output.stdout)), n64_installed(), "{output:?}");
}

/// The N64 expansion's part of the report `--expansions --json` gives, through the program at
/// `program`, of the installation at `root`; the run ends with status 0 and writes nothing to its
/// error stream, and the report names the N64 expansion first.
#[track_caller]
fn n64_report(program: &Path, root: &Path) -> Value {
    let args = [
        OsStr::new("--expansions"),
        root.as_os_str(),
        OsStr::new("--json"),
    ];
    let output = run_program(program, None, &args);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stderr), "", "{output:?}");
    let report: Value = serde_json::from_slice(&output.stdout).unwrap();
    let n64 = report["expansions"][0].clone();
    assert_eq!(n64["expansion"], N64, "{report}");
    n64
}

/// Every entry of the installation at `root`, as [`tree_entries`] gives them, but its lock and a
/// journal folder that holds nothing, which a change leaves made.
fn contents(root: &Path) -> Contents {
    let mut entries = tree_entries(root);
    entries.remove(&format!("{STATE_DIR}/{LOCK_FILE}"));
    let journals = format!("{STATE_DIR}/{JOURNAL_DIR}");
    let inside = format!("{journals}/");
    if !entries.keys().any(|path| path.starts_with(&inside)) {
        entries.remove(&journals);
    }
    entries
}

/// Every entry of the installation at `root` outside the N64 expansion's folder and the launcher's
/// state, with its time of change: what no change to the expansion, killed or not, nor its
/// recovery, may touch.
fn rest_of(root: &Path) -> BTreeMap<PathBuf, EntryState> {
    snapshot(root)
        .unwrap()
        .into_iter()
        .filter(|(path, _)| {
            !path.as_os_str().is_empty() && !path.starts_with(STATE_DIR) && !path.starts_with(N64)
        })
        .collect()
}

/// `contents` with the entry at the path `from`, and every entry below it, put at the path `to`
/// instead, or left out where `to` is none; each path with `/` between its names.
fn moved(contents: &Contents, from: &str, to: Option<&str>) -> Contents {
    let below = format!("{from}/");
    contents
        .iter()
        .filter_map(|(path, entry)| {
            let rest = if path == from {
                ""
            } else if let Some(rest) = path.strip_prefix(&below) {
                rest
            } else {
                return Some((path.clone(), entry.clone()));
            };
            let to = to?;
            let path = if rest.is_empty() {
                to.to_owned()
            } else {
                format!("{to}/{rest}")
            };
            Some((path, entry.clone()))
        })
        .collect()
}

/// The path of the entry `name` of the N64 expansion's folder in an installation, as [`contents`]
/// names it.
fn n64_entry(name: &str) -> String {
    format!("{N64}/{name}")
}

/// The path of the N64 expansion's receipt in the installation at `root`.
fn n64_receipt(root: &Path) -> PathBuf {
    root.join(N64).join(EXPANSION_RECEIPT)
}

/// The phase the N64 expansion's journal in the installation at `root` records, as the journal
/// writes it; `None` when none stands.
fn journal_phase(root: &Path) -> Option<String> {
    let path = root.join(STATE_DIR).join(JOURNAL_DIR).join(N64_JOURNAL);
    let bytes = match fs::read(&path) {
        Ok(bytes) => bytes,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return None,
        Err(error) => panic!("{}: {error}", path.display()),
    };
    let journal: Value = serde_json::from_slice(&bytes).unwrap();
    let phase = journal["phase"]
        .as_str()
        .unwrap_or_else(|| panic!("{journal}"));
    Some(phase.to_owned())
}

/// The N64 expansion's stagings in the state folder of the installation at `root`.
fn n64_stagings(root: &Path) -> Vec<String> {
    folder_names(&root.join(STATE_DIR))
        .unwrap()
        .into_iter()
        .filter(|name| name.starts_with(N64_STAGING_PREFIX))
        .collect()
}

/// What an install of the N64 expansion that nothing stopped left of an installation: every entry,
/// and what the receipt beside the tree holds.
struct Installed {
    /// Every entry, as [`contents`] gives them.
    contents: Contents,
    /// The receipt.
    receipt: String,
}

impl Installed {
    /// What the install left of the installation at `root`.
    fn of(root: &Path) -> Installed {
        Installed {
            contents: contents(root),
            receipt: fs::read_to_string(n64_receipt(root)).unwrap(),
        }
    }

    /// What an install of the same dump into the same base holds, which the installation at `root`
    /// holds when it left one: these entries, the receipt byte for byte but for the time it
    /// records the tree was installed and checked, which the system's clock gives each install. A
    /// receipt missing at `root` gives these entries as they are, which a comparison then refuses.
    fn at(&self, root: &Path) -> Contents {
        let Ok(receipt) = fs::read_to_string(n64_receipt(root)) else {
            return self.contents.clone();
        };
        let ours = install_time(&self.receipt);
        let theirs = install_time(&receipt);
        assert_eq!(theirs.len(), ours.len(), "{receipt}");
        // Once as the install's time and once as the check's.
        assert_eq!(self.receipt.matches(&ours).count(), 2, "{}", self.receipt);
        let expected = self.receipt.replace(&ours, &theirs);
        let mut entries = self.contents.clone();
        entries.insert(
            n64_entry(EXPANSION_RECEIPT),
            Some(sha256_hex(expected.as_bytes())),
        );
        entries
    }
}

/// When the expansion receipt `receipt` says its tree was installed, which an install's receipt
/// gives as the time of its check too.
#[track_caller]
fn install_time(receipt: &str) -> String {
    let value: Value = serde_json::from_str(receipt).unwrap();
    let installed = value["installed"]
        .as_str()
        .unwrap_or_else(|| panic!("{value}"));
    assert_eq!(value["checked"], installed, "{value}");
    installed.to_owned()
}

/// What a kill at one pass of a change to the N64 expansion leaves, and what the next start's
/// recovery makes of it.
#[derive(Clone, Copy, Debug)]
struct Kill {
    /// The phase the change's journal was left at, as the journal writes it; `None` where none
    /// stands.
    phase: Option<&'static str>,
    /// What the recovery's `n64:` line reports of the change.
    outcome: &'static str,
    /// Whether the expansion is left as the change leaves it, rather than as it stood before.
    changed: bool,
}

/// A kill before the change's journal was written: its staging alone, which the next start sweeps.
const BEFORE_THE_JOURNAL: Kill = Kill {
    phase: None,
    outcome: "nothing",
    changed: false,
};

/// A kill once everything was staged and before anything moved: the change taken back.
const STAGED: Kill = Kill {
    phase: Some("staged"),
    outcome: "rolledBack",
    changed: false,
};

/// A kill while the change's moves were under way, before what decides it was moved: the change
/// taken back.
const TAKEN_BACK: Kill = Kill {
    phase: Some("swapping"),
    outcome: "rolledBack",
    changed: false,
};

/// A kill while the change's moves were under way, once what decides it was moved, or at any move
/// of a removal: the change finished.
const FINISHED: Kill = Kill {
    phase: Some("swapping"),
    outcome: "finished",
    changed: true,
};

/// A kill once the change stood, its cleanup left: the cleanup done.
const COMMITTED: Kill = Kill {
    phase: Some("committed"),
    outcome: "cleanedUp",
    changed: true,
};

/// A kill once the change's journal was gone: nothing left to do.
const AFTER_THE_JOURNAL: Kill = Kill {
    phase: None,
    outcome: "nothing",
    changed: true,
};

/// Each point a change passes, by the name the fault variable takes, with what a kill at each of
/// its passes leaves, in turn.
type Passes = [(&'static str, &'static [Kill])];

/// The passes of an install of the N64 expansion into an installation without its folder: the
/// tree extracted, its receipt staged and the journal written as staged; the journal moved to
/// swapping, and to committed; the expansion's folder made, the tree put in place and then the
/// receipt, which decides it; the staging removed, then the journal.
const INSTALL_PASSES: [(&str, &[Kill]); 4] = [
    (
        EXPANSION_STAGE,
        &[BEFORE_THE_JOURNAL, BEFORE_THE_JOURNAL, STAGED],
    ),
    (EXPANSION_COMMIT, &[TAKEN_BACK, COMMITTED]),
    (EXPANSION_PUBLISH, &[TAKEN_BACK, FINISHED, FINISHED]),
    (EXPANSION_CLEANUP, &[COMMITTED, AFTER_THE_JOURNAL]),
];

/// The passes of the moves of a removal of the N64 expansion, on and alone in its folder: the tree
/// moved out, then the receipt; a removal is finished whatever it has moved.
const REMOVAL_RETIRE_PASSES: [(&str, &[Kill]); 1] = [(EXPANSION_RETIRE, &[FINISHED, FINISHED])];

/// The passes of a switch of the N64 expansion off: its journal written; the tree renamed, which
/// decides it; the journal removed.
const SWITCH_PASSES: [(&str, &[Kill]); 3] = [
    (EXPANSION_COMMIT, &[TAKEN_BACK]),
    (EXPANSION_PUBLISH, &[FINISHED]),
    (EXPANSION_CLEANUP, &[AFTER_THE_JOURNAL]),
];

/// A change to the N64 expansion that the kill tests make through the program, and what it
/// leaves.
struct KilledChange<'a> {
    /// The words of `--expansion` that ask for it, after the installation's folder.
    action: &'a [&'a OsStr],
    /// Lays out what stands before it in the installation at the root it is given.
    lay: &'a dyn Fn(&Path),
    /// The phases a run of it that nothing stops goes through, in turn.
    phases: &'a [&'a str],
    /// What such a run reports once the change stands.
    made: &'a [String],
    /// The expansion's state as `--expansions` reports it before the change, then once it stands.
    states: [&'a str; 2],
    /// What the installation at the root it is given holds once the change stands there, from what
    /// it held before.
    after: &'a dyn Fn(&Contents, &Path) -> Contents,
    /// Each point it passes, with what a kill at each pass leaves.
    passes: &'a Passes,
}

/// Makes `change` in a fresh installation for each run, in a folder of `dir`'s own named after the
/// pass, for `platform`: killed at each pass of each point it names in turn, then once past the
/// last pass of each, where it must run to its end and stand. After each kill, recovers the
/// installation through the program as the next start does, and holds what the kill left, what the
/// recovery reported and what it left to what `change` says: the installation as it stood before
/// the change, or as the change leaves it, every entry outside the expansion's folder and the
/// launcher's state as it was, to its time of change.
fn every_pass_recovers(dir: &Path, platform: Platform, change: &KilledChange<'_>) {
    let program = Path::new(PROGRAM);
    for &(point, kills) in change.passes {
        for at in 1..=kills.len() + 1 {
            let fault = format!("{point}:{at}");
            let root = expansion_base(dir, &fault.replace([':', '.'], "-"), platform);
            (change.lay)(&root);
            backdate(&root).unwrap();
            let before = contents(&root);
            let rest = rest_of(&root);
            let ran = change_n64(program, &root, change.action, Some(&fault));
            let Some(kill) = kills.get(at - 1) else {
                // Past the point's last pass: the change runs to its end.
                assert_eq!(ran.status.code(), Some(0), "{fault}: {ran:?}");
                assert_eq!(text(&ran.stderr), "", "{fault}: {ran:?}");
                let out = text(&ran.stdout);
                assert_eq!(phases_of(out), change.phases, "{fault}: {ran:?}");
                assert_eq!(results(out), change.made, "{fault}: {ran:?}");
                let after = (change.after)(&before, &root);
                assert_settled(&root, (&after, change.states[1]), &rest, &fault);
                continue;
            };
            assert_eq!(ran.status.code(), Some(KILLED), "{fault}: {ran:?}");
            assert_eq!(text(&ran.stderr), "", "{fault}: {ran:?}");
            assert!(results(text(&ran.stdout)).is_empty(), "{fault}: {ran:?}");
            assert_eq!(journal_phase(&root).as_deref(), kill.phase, "{fault}");
            // A kill before the journal leaves the staging alone, which the next start sweeps.
            let swept = if kill.phase.is_none() && !kill.changed {
                let stagings = n64_stagings(&root);
                assert_eq!(stagings.len(), 1, "{fault}: {stagings:?}");
                stagings
            } else {
                Vec::new()
            };

            let recovered =
                run_program(program, None, &[OsStr::new("--recover"), root.as_os_str()]);
            assert_eq!(recovered.status.code(), Some(0), "{fault}: {recovered:?}");
            assert_eq!(text(&recovered.stderr), "", "{fault}: {recovered:?}");
            let out = text(&recovered.stdout);
            let phases: &[&str] = match (kill.phase, swept.is_empty()) {
                (Some(_), _) => &[RECOVER_EXPANSION.0, FINISH_CLEANUP.0],
                (None, false) => &[FINISH_CLEANUP.0],
                (None, true) => &[],
            };
            assert_eq!(phases_of(out), phases, "{fault}: {recovered:?}");
            let mut lines = vec![
                "install: nothing".to_owned(),
                "update: nothing".to_owned(),
                format!("{N64}: {}", kill.outcome),
                "dreamcast: nothing".to_owned(),
            ];
            lines.extend(swept.iter().map(|name| format!("swept: {name}")));
            assert_eq!(results(out), lines, "{fault}: {recovered:?}");
            let (expected, state) = if kill.changed {
                ((change.after)(&before, &root), change.states[1])
            } else {
                (before, change.states[0])
            };
            assert_settled(&root, (&expected, state), &rest, &fault);
        }
    }
}

/// Checks that the installation at `root` holds `expected`, nothing of a change to an expansion
/// left in its state folder, and that `--expansions` reports the N64 expansion in `state`, with no
/// change of its own left unfinished and no cleanup pending; and that every entry outside the
/// expansion's folder and the launcher's state is as `rest`, to its time of change.
#[track_caller]
fn assert_settled(
    root: &Path,
    (expected, state): (&Contents, &str),
    rest: &BTreeMap<PathBuf, EntryState>,
    context: &str,
) {
    assert_eq!(contents(root), *expected, "{context}");
    assert!(
        rest_of(root) == *rest,
        "{context}: what lies outside the expansion's folder changed"
    );
    let report = n64_report(Path::new(PROGRAM), root);
    assert_eq!(report["state"], state, "{context}: {report}");
    assert_eq!(report["reason"], Value::Null, "{context}: {report}");
    assert_eq!(report["cleanupPending"], false, "{context}: {report}");
}

#[test]
fn an_expansion_installed_without_a_window_is_found_by_the_game_search() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    // A base installed from a disc's image by a launcher file without a window, a save of the
    // player's in it.
    let inputs = InstallInputs::new(dir.path(), platform, &kill_test_game(platform));
    let root = dir.path().join(GAME);
    let output = inputs.install(&root, None);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(results(text(&output.stdout)), [installed_line(&root)]);
    fs::write(root.join(SAVES_FOLDER).join(SAVE), SAVE_BYTES).unwrap();
    let dump = n64_dump(dir.path());
    backdate(&root).unwrap();
    let rest = rest_of(&root);

    // The same launcher file installs the N64 expansion from the tests' own ROM.
    let add = [OsStr::new(ADD_ACTION), dump.as_os_str()];
    let output = change_n64(&inputs.launcher, &root, &add, None);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stderr), "", "{output:?}");
    let out = text(&output.stdout);
    assert_eq!(phases_of(out), N64_INSTALL_PHASES, "{output:?}");
    assert_eq!(results(out), n64_installed(), "{output:?}");

    // Its tree is the one the program's extraction writes for the same ROM.
    let extraction = dir.path().join(EXTRACTION);
    let args = [
        OsStr::new("--extract"),
        OsStr::new(N64),
        dump.as_os_str(),
        OsStr::new("--output"),
        extraction.as_os_str(),
        OsStr::new("--strict"),
        OsStr::new("script"),
    ];
    let extracted = run_program(Path::new(PROGRAM), None, &args);
    assert_eq!(extracted.status.code(), Some(0), "{extracted:?}");
    let tree = root.join(N64).join(EXTRACTED);
    assert!(
        tree_entries(&tree) == tree_entries(&extraction),
        "the installed tree is not the extraction's"
    );

    // Reported on, the expansion is on, and the copy the game would use is its own tree, whose
    // two maps it lists.
    let report = n64_report(&inputs.launcher, &root);
    assert_eq!(report["state"], ON, "{report}");
    assert_eq!(report["trees"], serde_json::json!([EXTRACTED]), "{report}");
    assert_eq!(report["cleanupPending"], false, "{report}");
    assert_eq!(report["receipt"]["verified"], "cartridge", "{report}");
    let levels = strip_verbatim(&fs::canonicalize(tree.join(LEVELS)).unwrap());
    assert_eq!(report["used"]["place"], "own", "{report}");
    assert_eq!(
        report["used"]["levels"],
        levels.display().to_string(),
        "{report}"
    );
    assert_eq!(report["used"]["maps"], 2, "{report}");

    // Nothing but the expansion's folder changed: the game stands as its install left it, the
    // player's save among it, and the launcher's state holds what an installation keeps once its
    // jobs are done; the image, the launcher file and the dump are as they were.
    assert!(
        rest_of(&root) == rest,
        "what lies outside the expansion's folder changed"
    );
    assert_eq!(inspect_json(&root)["state"], "installed");
    let state = root.join(STATE_DIR);
    assert_eq!(
        folder_names(&state).unwrap(),
        [
            DISC_FILES,
            JOURNAL_DIR,
            LAUNCH_SETTINGS,
            LOCK_FILE,
            RECEIPT_FILE
        ]
    );
    assert!(folder_names(&state.join(JOURNAL_DIR)).unwrap().is_empty());
    inputs.assert_untouched();
    assert!(
        fs::read(&dump).unwrap() == expansion_rom().bytes,
        "the dump changed"
    );
}

#[test]
fn an_expansion_install_killed_at_each_expansion_point_recovers() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let dump = n64_dump(dir.path());
    // What an install nothing stops leaves, which a recovery that finishes one leaves too.
    let reference = expansion_base(dir.path(), REFERENCE, platform);
    install_n64(&reference, &dump);
    let installed = Installed::of(&reference);
    let add = [OsStr::new(ADD_ACTION), dump.as_os_str()];
    let made = n64_installed();
    every_pass_recovers(
        dir.path(),
        platform,
        &KilledChange {
            action: &add,
            lay: &|_| {},
            phases: &N64_INSTALL_PHASES,
            made: &made,
            states: [ABSENT, ON],
            after: &|_, root| installed.at(root),
            passes: &INSTALL_PASSES,
        },
    );
    assert!(
        fs::read(&dump).unwrap() == expansion_rom().bytes,
        "the dump changed"
    );
}

#[test]
fn an_expansion_removal_killed_at_each_retire_recovers() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let dump = n64_dump(dir.path());
    let remove = [OsStr::new(REMOVE_ACTION)];
    let made = [
        format!("removed: {N64}"),
        format!("retired: {EXTRACTED}"),
        format!("retired: {EXPANSION_RECEIPT}"),
    ];
    // Removed, the expansion's folder goes with the names the launcher owns, since nothing else
    // stood in it; the player's save stays as it was.
    every_pass_recovers(
        dir.path(),
        platform,
        &KilledChange {
            action: &remove,
            lay: &|root| install_n64(root, &dump),
            phases: &REMOVAL_PHASES,
            made: &made,
            states: [ON, ABSENT],
            after: &|before, _| moved(before, N64, None),
            passes: &REMOVAL_RETIRE_PASSES,
        },
    );
}

#[test]
fn a_switch_killed_at_each_pass_recovers() {
    let Some(platform) = this_platform() else {
        return;
    };
    let _one = one_run_at_a_time();
    let dir = tempfile::tempdir().unwrap();
    let dump = n64_dump(dir.path());
    let off = [OsStr::new(OFF_ACTION)];
    let made = [format!("switched: {N64} {OFF_ACTION}")];
    let (on_tree, off_tree) = (n64_entry(EXTRACTED), n64_entry(EXTRACTED_OFF));
    // Switched off, the tree stands byte for byte under the other name, beside the same receipt.
    every_pass_recovers(
        dir.path(),
        platform,
        &KilledChange {
            action: &off,
            lay: &|root| install_n64(root, &dump),
            phases: &SWITCH_PHASES,
            made: &made,
            states: [ON, OFF],
            after: &|before, _| moved(before, &on_tree, Some(&off_tree)),
            passes: &SWITCH_PASSES,
        },
    );
}

/// Runs the program's signing of the checksum list at `list` for the release `release`, to its end.
fn sign_test(list: &Path, release: &str) -> Output {
    let args = [
        OsStr::new("--sign-test"),
        list.as_os_str(),
        OsStr::new(release),
    ];
    run_program(Path::new(PROGRAM), None, &args)
}

/// The checksum list of `platform`'s newest release on the loopback feed at `base`, fetched and
/// checked as an update fetches and checks one, by a launcher of the program's version trusting
/// the keys a build with the test hooks trusts.
fn checked_list(base: &str, platform: Platform) -> Result<CheckedList, ReleaseError> {
    let config = FeedConfig::loopback(base, VERSION).unwrap_or_else(|error| panic!("{error}"));
    let feed = Feed::new(config);
    let cancel = Cancel::default();
    let scan = feed.scan(None, platform, &cancel)?;
    let release = scan.candidate.expect("the feed holds a release");
    feed.check_list(&release, &cancel)
}

#[test]
fn sign_test_writes_a_signature_the_feed_accepts() {
    let Some(platform) = this_platform() else {
        return;
    };
    let dir = tempfile::tempdir().unwrap();
    let feed = LoopbackFeed::start();
    let base = feed.base();
    let later = version(LATER);
    // A release's checksum list, as the release writes it, under the name the release gives it.
    let list = ReleaseRow::new_line(&base, LATER, platform.as_str(), UNREAD_LAUNCHER, None)
        .checksum_list();
    let list_name = checksums_asset(&later, platform);
    let list_path = dir.path().join(&list_name);
    fs::write(&list_path, &list).unwrap();

    // The program signs it into a new file beside it, under the name the release gives the
    // signature, and leaves the list as it was.
    let output = sign_test(&list_path, LATER);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    assert_eq!(text(&output.stderr), "", "{output:?}");
    let signature_path = dir.path().join(signature_asset(&later, platform));
    assert_eq!(
        text(&output.stdout),
        format!("signed: {}\n", signature_path.display())
    );
    assert!(fs::read(&list_path).unwrap() == list, "the list changed");
    let signature = fs::read(&signature_path).unwrap();

    // The feed takes a release that carries the list and that signature: it fetches both, the
    // list then its signature, each through the redirect a download answers, and nothing of the
    // launcher file; the signature verifies by the key this build trusts, and the list gives the
    // launcher file the digest GitHub gives it.
    let row = ReleaseRow::new_line(
        &base,
        LATER,
        platform.as_str(),
        UNREAD_LAUNCHER,
        Some(&signature),
    );
    let signed = Published {
        row,
        files: vec![UNREAD_LAUNCHER.to_vec(), list.clone(), signature.clone()],
    };
    feed.publish(&[&signed]);
    let checked = checked_list(&base, platform).unwrap_or_else(|error| panic!("{error}"));
    assert!(checked.signed());
    assert!(
        checked.bytes == list,
        "the list checked is not the list signed"
    );
    assert!(
        checked.signature.as_deref() == Some(signature.as_slice()),
        "the signature checked is not the one the program wrote"
    );
    let targets: Vec<String> = feed
        .requests()
        .into_iter()
        .map(|request| request.target)
        .collect();
    let mut expected = vec![page_target()];
    for asset in &signed.row.assets[1..] {
        let url = asset.url.as_str().expect("a download URL");
        let target = url.strip_prefix(base.trim_end_matches('/')).unwrap();
        expected.extend([target.to_owned(), format!("/{STORAGE}{}", asset.name)]);
    }
    assert_eq!(targets, expected);
    assert_sent_as_the_launcher_sends(&feed);

    // A signature the program made of the same list for another release is refused for this
    // one, since what it was made for is part of what is signed.
    let elsewhere = dir.path().join("elsewhere");
    fs::create_dir(&elsewhere).unwrap();
    let other_list = elsewhere.join(&list_name);
    fs::write(&other_list, &list).unwrap();
    let output = sign_test(&other_list, VERSION);
    assert_eq!(output.status.code(), Some(0), "{output:?}");
    let other_signature = fs::read(elsewhere.join(signature_asset(&later, platform))).unwrap();
    let row = ReleaseRow::new_line(
        &base,
        LATER,
        platform.as_str(),
        UNREAD_LAUNCHER,
        Some(&other_signature),
    );
    feed.publish(&[&Published {
        row,
        files: vec![UNREAD_LAUNCHER.to_vec(), list, other_signature],
    }]);
    let refused = checked_list(&base, platform).unwrap_err();
    assert_eq!(refused.rule(), "signature", "{refused:?}");
    assert_eq!(
        refused.to_string(),
        format!(
            "The release's checksum list is not signed as this launcher requires: its trusted \
             comment gives the version \"{VERSION}\", not {LATER}"
        )
    );
}
