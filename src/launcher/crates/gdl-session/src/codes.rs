//! The codes of the problems the launcher's page shows, which its string table turns into words.
//! The crates below report a refusal by its kind and its values; this is the one place that gives
//! each refusal its code, so every code the page needs words for is in [`CODES`]. A job asked to
//! stop has no code: it ends as cancelled rather than failed, so it is never shown as a problem or
//! retried as one.

use std::io;

use gdl_extract::{ExtractError, VerifyError};
use gdl_files::{FilesError, Hold};
use gdl_install::expansions::{ExpansionError, ExpansionNotice, ExpansionRefusal, ExpansionState};
use gdl_install::{
    Blocker, DestinationError, FolderError, FolderState, GameStartError, GameUseError, IconError,
    InstallError, InstallNotice, LaunchError, LaunchSettingsError, LockError, PayloadError,
    ReceiptError, RecoverError, RecoveryError, SectionsError, UpdateError, UpdateNotice, Warning,
};
use gdl_media::{DiscRule, DumpRefusal, GameCubeRule, MediaError, RomRule, TplRule};
use gdl_release::ReleaseError;

use crate::error::{Action, ArgType, SessionError};
use crate::extraction::ExtractionError;
use crate::game::GameExit;
use crate::prefs::PrefsError;
use crate::privilege::Refusal;
use crate::window_start::StartRefusal;

/// A runtime zip, or the launcher file that carries one, breaks a rule the launcher holds it to,
/// or does not hold the bytes its records give; or a runtime changes more names than an update's
/// journal can list.
const PAYLOAD_DAMAGED: &str = "payload.damaged";

/// Looking at, reading or writing a file or folder failed; or an expansion's folder, or the
/// installation it lies in, is on another volume or mount than the launcher's state, where no
/// rename reaches.
const IO_FAILED: &str = "io.failed";

/// A session request names no running job, overlaps one, or its worker panicked.
const INTERNAL: &str = "internal";

/// Writing a file found the disk full or the quota spent.
const SPACE_RAN_OUT: &str = "space.ranOut";

/// The volume of the folder chosen to install into has less room than the install needs, as
/// measured before anything is written; or the volume of an installation's state has less room
/// than an update needs for what it downloads or for what it stages, as measured before each. An
/// expansion's install or repair shows it too when that volume has less room than the new tree
/// needs beside what stands, as measured before the tree is written, and removing the old tree
/// first would not make that room either.
const SPACE_INSUFFICIENT: &str = "space.insufficient";

/// A link or a junction stands where the launcher looks before it changes anything: the
/// installation's folder, a folder above it, or what the launcher reads of the installation's own,
/// its state folder, the lock file, the journal folder and the journals, the receipt and the files
/// the receipt pins; a name of the runtime an update moves, or a folder on the way to one, which
/// the update looks at again before each move; the folder chosen to install into, or a folder
/// above it; the folder chosen for an expansion's tree, or a folder above it; an expansion's tree
/// being checked, a folder above it, or a manifest's place in it as the manifest is read; or, for
/// a change to an expansion, its folder in the installation, a name the launcher owns there,
/// anything in a tree the change measures, or a place on the way of what the change stages,
/// writes or moves, which it looks at again before each move.
const FOLDER_LINKS: &str = "folder.links";

/// A folder the launcher is to use is not one: nothing, or something other than a folder, is at
/// the installation's path; nothing on the path of the folder chosen to install into is there, its
/// drive included, or the nearest entry on it that is there is no folder; or the folder chosen for
/// an expansion's tree ends in no name the launcher makes a folder with, or the folder it is to be
/// made in is not there or is no folder.
const FOLDER_NOT_DIRECTORY: &str = "folder.notDirectory";

/// The launcher may not write where it must, such as the game's executable or the folder chosen
/// to install into.
const FOLDER_NOT_WRITABLE: &str = "folder.notWritable";

/// The file system of the folder chosen to install into ignores letter case, which on Linux keeps
/// the game's executable from standing beside the disc's folder of the same name.
const FOLDER_IGNORES_CASE: &str = "folder.ignoresCase";

/// The file system of the folder chosen to install into runs no program, as a Linux `noexec`
/// mount does.
const FOLDER_NOEXEC: &str = "folder.noexec";

/// The folder holds an installation that another installer, the alpha's, made, which the launcher
/// leaves as it is, or the path chosen holds one of the names by which the launcher knows such an
/// installation, which it never writes.
const FOLDER_OTHER_INSTALLER: &str = "folder.otherInstaller";

/// Something is already where the launcher was to put what it made, and the launcher never
/// replaces what it did not make. An expansion's install shows it too when a name the launcher
/// owns in the expansion's folder already stands there, which a repair takes instead; and an
/// expansion's adoption when a receipt already stands beside the tree, which is the launcher's
/// own, or one a repair replaces where it cannot be read.
const FOLDER_COLLISION: &str = "folder.collision";

/// The folder chosen for an expansion's tree, or to install into, lies in an installation, or in a
/// folder being made into one, where only the installation's own jobs write.
const FOLDER_INSIDE_INSTALLATION: &str = "folder.insideInstallation";

/// The path of the folder chosen to install into, or of the installation an expansion is installed
/// into or repaired in, is longer than the game can reach its files below, on Windows.
const PATH_TOO_LONG: &str = "path.tooLong";

/// A cloud provider keeps the folder chosen to install into in sync, and may take the game's
/// files off the device: a warning, which refuses nothing.
const FOLDER_CLOUD_SYNCED: &str = "folder.cloudSynced";

/// The folder chosen to install into lies in one of the user's known folders, such as Documents,
/// where Controlled Folder Access, when it is on, keeps the game from saving beside itself: a
/// warning, which refuses nothing.
const FOLDER_PROTECTED: &str = "folder.protected";

/// The path of the folder chosen to install into is not ASCII, on a Windows build before 1903,
/// which ignores the game's UTF-8 code page: a warning, which refuses nothing.
const FOLDER_NON_ASCII_OLD_WINDOWS: &str = "folder.nonAsciiOldWindows";

/// Another job holds the installation's lock.
const LOCK_BUSY: &str = "lock.busy";

/// The game is running from the installation.
const GAME_RUNNING: &str = "game.running";

/// The installation's executable is not there.
const GAME_MISSING: &str = "game.missing";

/// The game did not start and print its version.
const GAME_PROBE_FAILED: &str = "game.probeFailed";

/// The system refused to start the game's program when Play asked for it.
const GAME_START_FAILED: &str = "game.startFailed";

/// The game stopped before ten seconds, with an error status, or after a signal.
const GAME_EXITED_UNEXPECTEDLY: &str = "game.exitedUnexpectedly";

/// The launcher's receipt cannot be read, or disagrees with the files it pins, or the release
/// record it pins names a file no runtime holds.
const INSTALL_RECEIPT_INVALID: &str = "install.receiptInvalid";

/// The installation is for another platform than the one the launcher was built for.
const INSTALL_OTHER_PLATFORM: &str = "install.otherPlatform";

/// A later launcher wrote the installation's state: the game stays playable, and this launcher
/// changes nothing. An expansion shows it too when a later launcher wrote the installation's state
/// or the expansion's receipt, when its tree is of a later layout than this launcher writes, or
/// when this launcher is older than the installed release, since this launcher then changes
/// nothing of the expansion either. A change to the expansion, or its plan, is refused with it
/// when a later launcher wrote the installation's state or the expansion's receipt, or the tree is
/// of a later layout.
const STATE_NEWER_LAUNCHER: &str = "state.newerLauncher";

/// A journal of a job left unfinished cannot be read, so that job is left as it is. A change to an
/// expansion, or its plan, reports it when that expansion's own journal cannot be read.
const JOURNAL_UNREADABLE: &str = "journal.unreadable";

/// A job left unfinished can be neither finished nor taken back, since what its journal records
/// does not match what the folder holds: the folder is left as it is, the journal with it. An
/// update taken back because something was put in a place it was moving a file into reports it
/// too. So does an expansion's change when a place it was moving a name into was taken meanwhile,
/// or when taking it back finds the folder no longer as its journal records; and a change to an
/// expansion whose interrupted change was left as it stood because its journal does not match the
/// folder, or because its recovery met a link, or a refusal of a move or a removal that is not
/// Windows' answer to another program's hold or to the folder's permissions.
const RECOVER_FAILED: &str = "recover.failed";

/// The system runs the launcher and the game, which are x64 programs, only by emulating them, as
/// Windows on ARM64 does.
const SYSTEM_UNSUPPORTED: &str = "system.unsupported";

/// The window does not start with an administrator's elevated token.
const ELEVATED_REFUSED: &str = "elevated.refused";

/// The window does not start as root unless the player allows it.
const ROOT_REFUSED: &str = "root.refused";

/// No WebView2 runtime answers, so the window cannot open.
const WEBVIEW_MISSING: &str = "webview.missing";

/// The WebView2 runtime is older than the floor the window is built against.
const WEBVIEW_TOO_OLD: &str = "webview.tooOld";

/// The window's web view could not be built, including a retry with a temporary profile.
const WINDOW_FAILED_TO_START: &str = "window.failedToStart";

/// The dump is nothing the launcher knows: its content is that of no container the launcher reads,
/// nor of one it knows to refuse.
const SOURCE_UNRECOGNIZED: &str = "source.unrecognized";

/// The dump is of another game.
const SOURCE_OTHER_GAME: &str = "source.otherGame";

/// The dump is of the game, but of another region or revision than the one the launcher installs
/// from.
const SOURCE_OTHER_REVISION: &str = "source.otherRevision";

/// The dump is for another console than the expansion it was given for, such as a disc given as
/// the N64 expansion's cartridge.
const SOURCE_WRONG_SLOT: &str = "source.wrongSlot";

/// The dump comes in a container the launcher does not read, such as a compressed disc image or a
/// cue sheet that keeps the whole disc in one file.
const SOURCE_UNSUPPORTED_CONTAINER: &str = "source.unsupportedContainer";

/// The dump is a DiscJuggler image, a copy rebuilt for a CD-R, rather than a dump of the GD-ROM.
const DUMP_DC_CDI: &str = "dump.dc.cdi";

/// The dump is an archive, to unpack first.
const SOURCE_ARCHIVE: &str = "source.archive";

/// Part of the dump is not there: a file it needs is missing, or ends before what it must hold.
const SOURCE_INCOMPLETE: &str = "source.incomplete";

/// The dump breaks a rule of its format, or holds files that would make a tree that breaks one.
const SOURCE_DAMAGED: &str = "source.damaged";

/// The dump's bytes, or a file's, are not the ones the launcher holds them to, or a file of the
/// dump changed while it was read.
const DUMP_HASH_MISMATCH: &str = "dump.hashMismatch";

/// The release feed, or a file of a release, could not be reached: the host's name did not
/// resolve, the connection was refused, reset or broken off, the network or the host could not be
/// reached, or the host did not answer in time.
const NET_OFFLINE: &str = "net.offline";

/// A request to the release feed, or for a file of a release, failed in another way than an
/// unreachable host, a spent limit or a host the launcher never fetches from: a secure connection
/// that could not be made, an answer that was neither success, a redirect nor a rate limit, too
/// many redirects, a releases list that is too large, is not in the form GitHub writes or runs
/// past the pages the launcher reads, or a proxy setting the request cannot go through.
const NET_FAILED: &str = "net.failed";

/// GitHub refused the request because its limit on requests made without an account is spent. It
/// is a refusal rather than a hold, since the limit can last up to an hour; the failure carries
/// when the feed may be asked again.
const NET_RATE_LIMITED: &str = "net.rateLimited";

/// A request, or a redirect it was sent on, would have reached a place the launcher never fetches
/// from: a host other than GitHub's release hosts, or one of them by a URL that is not HTTPS,
/// names a user or names another port than HTTPS's own.
const NET_UNTRUSTED_HOST: &str = "net.untrustedHost";

/// A release lacks a file it must carry, lists one twice, or gives one no sound state, size,
/// digest or download address; its checksum list is not one the release scripts write, or does
/// not give the launcher's file GitHub's digest; or its launcher file, which matched both digests,
/// carries another release than its own, or on Linux comes in an archive that holds anything but
/// the launcher program alone.
const RELEASE_INCOMPLETE: &str = "release.incomplete";

/// A release's checksum list carries no signature the launcher accepts: it is malformed, made by
/// no key the launcher trusts, or names another file or release than the one it came with.
const RELEASE_SIGNATURE_INVALID: &str = "release.signatureInvalid";

/// A file downloaded from a release ran past the size the release publishes for it, ended short of
/// it, or does not have the digest the release gives it.
const DOWNLOAD_CORRUPT: &str = "download.corrupt";

/// A file of the installed game's runtime was changed or removed since it was installed, or the
/// launcher copy at the installation's top was changed, so the update changes nothing.
const UPDATE_OWNED_FILE_CHANGED: &str = "update.ownedFileChanged";

/// Something the launcher did not put there stands where the new release puts a file, or at a
/// folder on the way to one, and the launcher never replaces what it did not make.
const UPDATE_UNOWNED_FILE: &str = "update.unownedFile";

/// The new release names a file that differs from an installed one in letter case alone, which a
/// file system that ignores letter case takes for the same name.
const UPDATE_CASE_CHANGE: &str = "update.caseChange";

/// The previous update stands, but what it staged or moved aside could not all be removed yet, as
/// another program may still hold one of those files: the next start, or the next update, tries
/// again, and no update is made until that cleanup has finished.
const UPDATE_CLEANUP_PENDING: &str = "update.cleanupPending";

/// The launcher file that runs is older than the installation: the game stays playable, and this
/// launcher changes nothing, an unfinished job's recovery included, since the installation's jobs
/// may follow newer rules than its own.
const LAUNCHER_OLDER: &str = "launcher.older";

/// A copy of a Legends expansion's maps lies in the folder chosen to install into, or in a folder
/// above it, where the game installed there would find it and play it while no copy comes before
/// it in its search: a warning, which refuses nothing. An expansion's tree that is on and holds
/// maps shows it too when the game would use another copy, in the installation's game folder or
/// its assets folder, which its search comes to first; and an install or a repair that stands
/// reports it when the game would use another copy of the expansion's maps before the tree it put
/// in place, on.
const EXPANSION_SHADOWED: &str = "expansion.shadowed";

/// The folder holds no installation the launcher made, such as nothing at all, an alpha
/// installation or one whose receipt and files disagree, so it holds no expansion the launcher
/// shows or changes: a change to an expansion there, or its plan, is refused.
const EXPANSION_BASE_MISSING: &str = "expansion.baseMissing";

/// An expansion's tree is of an earlier layout than the launcher of the installed release writes.
const EXPANSION_LAYOUT_OUTDATED: &str = "expansion.layoutOutdated";

/// A tree the launcher did not write stands in an expansion's folder, as one copied there by hand
/// does; or a link, or something other than what the launcher writes there, stands at that folder
/// or at a name the launcher owns in it, or the system refuses a look at that folder or into it.
/// A change to the expansion, or its plan, is refused with it when something other than what the
/// launcher writes stands at that folder or at a name the launcher owns in it, or when the change
/// would act on a tree the launcher wrote no receipt for without adopting or replacing it.
const EXPANSION_FOREIGN: &str = "expansion.foreign";

/// Both of an expansion's trees stand, the one that is on and the one that is off: a change that
/// needs one tree, or its plan, is refused until one of them is kept.
const EXPANSION_TOGGLE_CONFLICT: &str = "expansion.toggleConflict";

/// An expansion's tree or its receipt does not hold: the receipt cannot be read or stands without
/// its tree, a manifest it pins is not at the tree's top or is another than the one it pins, the
/// tree's last check found damage, or the tree is on but holds no map the game would list. A tree
/// being checked shows it too when a manifest it must hold is not there, is too large to be one
/// or is not of its extractor's format, or when it holds more entries, or longer names, than any
/// tree an extraction writes. A change that needs the expansion's receipt is refused with it when
/// the receipt cannot be read, and one that takes a tree as it stands when the tree does not match
/// its manifests.
const EXPANSION_DAMAGED: &str = "expansion.damaged";

/// The volume of an installation's state has too little room for an expansion's new tree beside
/// the old one, as measured before the tree is written, but would have it once the old tree was
/// removed: the expansion can be removed and then added again.
const EXPANSION_SPACE_FOR_REPAIR: &str = "expansion.spaceForRepair";

/// What the player keeps lies at or below a name a change to an expansion would move: the dump it
/// reads or the one its receipt remembers, a disc's sheet and track files among them, or the
/// folder the game keeps the saves in; or the game's settings, which name that folder, cannot be
/// read, so where the saves lie cannot be told.
const EXPANSION_PLAYER_FILES_INSIDE: &str = "expansion.playerFilesInside";

/// Another program holds a file in an expansion's folder, or the folder's permissions refuse the
/// change, so that Windows refused a move or a removal there that a change to the expansion, or
/// the recovery of one left unfinished, made once the launcher's retries were spent.
const EXPANSION_IN_USE: &str = "expansion.inUse";

/// What a change asked of an expansion acts on does not stand in the expansion's folder, as when
/// another launcher removed it meanwhile: nothing of the expansion's for a removal, a repair, a
/// switch, an adoption or a check that names no tree; the tree named for a check or for keeping
/// one tree, while the other may stand; or the receipt for a forget.
const EXPANSION_ABSENT: &str = "expansion.absent";

/// Every code this module's functions give, each once: the codes the page's string table holds
/// words for.
pub const CODES: [&str; 66] = [
    PAYLOAD_DAMAGED,
    IO_FAILED,
    INTERNAL,
    SPACE_RAN_OUT,
    SPACE_INSUFFICIENT,
    FOLDER_LINKS,
    FOLDER_NOT_DIRECTORY,
    FOLDER_NOT_WRITABLE,
    FOLDER_IGNORES_CASE,
    FOLDER_NOEXEC,
    FOLDER_OTHER_INSTALLER,
    FOLDER_COLLISION,
    FOLDER_INSIDE_INSTALLATION,
    PATH_TOO_LONG,
    FOLDER_CLOUD_SYNCED,
    FOLDER_PROTECTED,
    FOLDER_NON_ASCII_OLD_WINDOWS,
    LOCK_BUSY,
    GAME_RUNNING,
    GAME_MISSING,
    GAME_PROBE_FAILED,
    GAME_START_FAILED,
    GAME_EXITED_UNEXPECTEDLY,
    INSTALL_RECEIPT_INVALID,
    INSTALL_OTHER_PLATFORM,
    STATE_NEWER_LAUNCHER,
    JOURNAL_UNREADABLE,
    RECOVER_FAILED,
    SYSTEM_UNSUPPORTED,
    ELEVATED_REFUSED,
    ROOT_REFUSED,
    WEBVIEW_MISSING,
    WEBVIEW_TOO_OLD,
    WINDOW_FAILED_TO_START,
    SOURCE_UNRECOGNIZED,
    SOURCE_OTHER_GAME,
    SOURCE_OTHER_REVISION,
    SOURCE_WRONG_SLOT,
    SOURCE_UNSUPPORTED_CONTAINER,
    DUMP_DC_CDI,
    SOURCE_ARCHIVE,
    SOURCE_INCOMPLETE,
    SOURCE_DAMAGED,
    DUMP_HASH_MISMATCH,
    NET_OFFLINE,
    NET_FAILED,
    NET_RATE_LIMITED,
    NET_UNTRUSTED_HOST,
    RELEASE_INCOMPLETE,
    RELEASE_SIGNATURE_INVALID,
    DOWNLOAD_CORRUPT,
    UPDATE_OWNED_FILE_CHANGED,
    UPDATE_UNOWNED_FILE,
    UPDATE_CASE_CHANGE,
    UPDATE_CLEANUP_PENDING,
    LAUNCHER_OLDER,
    EXPANSION_SHADOWED,
    EXPANSION_BASE_MISSING,
    EXPANSION_LAYOUT_OUTDATED,
    EXPANSION_FOREIGN,
    EXPANSION_TOGGLE_CONFLICT,
    EXPANSION_DAMAGED,
    EXPANSION_SPACE_FOR_REPAIR,
    EXPANSION_PLAYER_FILES_INSIDE,
    EXPANSION_IN_USE,
    EXPANSION_ABSENT,
];

/// What a refusal a job meets reports: that the job was asked to stop, or the problem it fails
/// with.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Report {
    /// The job was asked to stop, and ends as cancelled.
    Cancelled,
    /// The job fails with the problem this code names.
    Error(&'static str),
}

/// Where a refusal occurred: choosing a destination or working in an existing installation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ActionContext {
    /// A destination's finding or a fresh install's failure.
    Destination,
    /// A plan, job or read of an installation that already stands.
    Installation,
}

/// Actions for a problem, in primary-first order. The caller removes actions the folder cannot
/// take, such as Play without a game or opening an installed launcher without its copy. Context
/// keeps a refusal inside an installation from suggesting a different install destination.
/// Unknown codes offer nothing.
pub fn actions(code: &str, rule: &str, context: ActionContext) -> &'static [Action] {
    use Action::{
        ChooseFolder, ChooseSource, CopyDetails, OpenInstalledLauncher, OpenLog, OpenReleases,
        Play, RemoveThenAdd, Retry, Stop, UseDefaultFolder, UseInOtherSlot, UseSuggestedFolder,
    };

    match (code, rule, context) {
        (FOLDER_NOT_DIRECTORY, "unreachable", ActionContext::Installation) => {
            &[Retry, ChooseFolder, CopyDetails]
        }
        (FOLDER_NOT_WRITABLE, "executableNotWritable", _)
        | (FOLDER_LINKS | FOLDER_NOT_WRITABLE, _, ActionContext::Installation)
        | (SPACE_RAN_OUT | SPACE_INSUFFICIENT, _, ActionContext::Installation) => {
            &[Retry, CopyDetails]
        }
        (STATE_NEWER_LAUNCHER, "newerReceipt", _) => &[OpenReleases],
        (LAUNCHER_OLDER, "recoverUpdate", _) => &[OpenReleases, ChooseFolder, CopyDetails],
        (GAME_PROBE_FAILED, "probeFailed", _) => &[],
        (
            PAYLOAD_DAMAGED | RELEASE_INCOMPLETE | RELEASE_SIGNATURE_INVALID | DOWNLOAD_CORRUPT,
            _,
            _,
        ) => &[Retry, OpenReleases, CopyDetails],
        (
            IO_FAILED
            | RECOVER_FAILED
            | EXPANSION_IN_USE
            | UPDATE_CLEANUP_PENDING
            | GAME_PROBE_FAILED,
            _,
            _,
        ) => &[Retry, CopyDetails],
        (SPACE_RAN_OUT | SPACE_INSUFFICIENT, _, ActionContext::Destination) => {
            &[ChooseFolder, Retry]
        }
        (
            FOLDER_LINKS
            | FOLDER_NOT_DIRECTORY
            | FOLDER_NOT_WRITABLE
            | FOLDER_IGNORES_CASE
            | FOLDER_NOEXEC
            | FOLDER_INSIDE_INSTALLATION
            | PATH_TOO_LONG,
            _,
            _,
        ) => &[ChooseFolder, UseDefaultFolder],
        (FOLDER_OTHER_INSTALLER, _, _) => &[UseDefaultFolder, ChooseFolder],
        (FOLDER_COLLISION, _, _) => &[UseSuggestedFolder, UseDefaultFolder, ChooseFolder],
        (LOCK_BUSY | GAME_RUNNING, _, _) => &[Stop],
        (
            GAME_MISSING | INSTALL_RECEIPT_INVALID | INSTALL_OTHER_PLATFORM | JOURNAL_UNREADABLE,
            _,
            _,
        ) => &[ChooseFolder, CopyDetails],
        (STATE_NEWER_LAUNCHER, _, _) => &[Play, OpenInstalledLauncher, OpenReleases],
        (LAUNCHER_OLDER, _, _) => &[OpenInstalledLauncher, Play],
        (SOURCE_WRONG_SLOT, _, _) => &[UseInOtherSlot, ChooseSource],
        (
            SOURCE_UNRECOGNIZED
            | SOURCE_OTHER_GAME
            | SOURCE_OTHER_REVISION
            | SOURCE_UNSUPPORTED_CONTAINER
            | DUMP_DC_CDI
            | SOURCE_ARCHIVE
            | SOURCE_INCOMPLETE
            | SOURCE_DAMAGED
            | DUMP_HASH_MISMATCH,
            _,
            _,
        ) => &[ChooseSource],
        (NET_OFFLINE | NET_FAILED | NET_UNTRUSTED_HOST, _, _) => &[Retry],
        (
            INTERNAL
            | UPDATE_OWNED_FILE_CHANGED
            | UPDATE_UNOWNED_FILE
            | UPDATE_CASE_CHANGE
            | EXPANSION_BASE_MISSING
            | EXPANSION_LAYOUT_OUTDATED
            | EXPANSION_FOREIGN
            | EXPANSION_TOGGLE_CONFLICT
            | EXPANSION_DAMAGED
            | EXPANSION_PLAYER_FILES_INSIDE
            | EXPANSION_ABSENT,
            _,
            _,
        ) => &[CopyDetails],
        (EXPANSION_SPACE_FOR_REPAIR, _, _) => &[RemoveThenAdd, CopyDetails],
        (GAME_START_FAILED, _, _) => &[Retry, OpenLog, CopyDetails],
        (GAME_EXITED_UNEXPECTEDLY, _, _) => &[Play, OpenLog, CopyDetails],
        (
            NET_RATE_LIMITED
            | SYSTEM_UNSUPPORTED
            | ELEVATED_REFUSED
            | ROOT_REFUSED
            | WEBVIEW_MISSING
            | WEBVIEW_TOO_OLD
            | WINDOW_FAILED_TO_START
            | FOLDER_CLOUD_SYNCED
            | FOLDER_PROTECTED
            | FOLDER_NON_ASCII_OLD_WINDOWS
            | EXPANSION_SHADOWED,
            _,
            _,
        ) => &[],
        _ => &[],
    }
}

/// The arguments that can accompany one wording rule. Optional values are listed when present.
#[derive(Clone, Copy, Debug)]
pub(crate) struct ArgumentSchema {
    pub code: &'static str,
    pub rule: &'static str,
    pub args: &'static [(&'static str, ArgType)],
}

const PATH_ARGS: &[(&str, ArgType)] = &[("path", ArgType::Path)];
const IO_ARGS: &[(&str, ArgType)] = &[("path", ArgType::Path), ("file", ArgType::Path)];
const NAME_ARGS: &[(&str, ArgType)] = &[("name", ArgType::Text)];
const FILE_NAME_ARGS: &[(&str, ArgType)] = &[("name", ArgType::Path)];
const SPACE_ARGS: &[(&str, ArgType)] = &[("needed", ArgType::Bytes), ("available", ArgType::Bytes)];
const OLDER_ARGS: &[(&str, ArgType)] = &[
    ("running", ArgType::Version),
    ("installed", ArgType::Version),
];
const TOO_LONG_ARGS: &[(&str, ArgType)] = &[("units", ArgType::Count), ("limit", ArgType::Count)];
const PROTECTED_ARGS: &[(&str, ArgType)] =
    &[("folder", ArgType::KnownFolder), ("path", ArgType::Path)];
const WINDOWS_BUILD_ARGS: &[(&str, ArgType)] = &[("build", ArgType::Count)];
const LEGENDS_COPY_ARGS: &[(&str, ArgType)] =
    &[("expansion", ArgType::Expansion), ("levels", ArgType::Path)];

const fn arguments(
    code: &'static str,
    rule: &'static str,
    args: &'static [(&'static str, ArgType)],
) -> ArgumentSchema {
    ArgumentSchema { code, rule, args }
}

/// Rules with wording values. Every other rule carries no wording arguments.
pub(crate) const ARGUMENT_SCHEMAS: &[ArgumentSchema] = &[
    arguments(
        SYSTEM_UNSUPPORTED,
        "unsupported",
        &[("nativeMachine", ArgType::Count)],
    ),
    arguments(FOLDER_OTHER_INSTALLER, "reservedName", NAME_ARGS),
    arguments(
        FOLDER_OTHER_INSTALLER,
        "otherInstaller",
        &[("markers", ArgType::Names)],
    ),
    arguments(FOLDER_NOT_DIRECTORY, "unreachable", PATH_ARGS),
    arguments(FOLDER_NOT_DIRECTORY, "notDirectory", PATH_ARGS),
    arguments(FOLDER_NOT_DIRECTORY, "absent", PATH_ARGS),
    arguments(FOLDER_LINKS, "links", PATH_ARGS),
    arguments(FOLDER_LINKS, "link", PATH_ARGS),
    arguments(FOLDER_INSIDE_INSTALLATION, "insideInstallation", PATH_ARGS),
    arguments(FOLDER_COLLISION, "collision", &[("names", ArgType::Names)]),
    arguments(FOLDER_COLLISION, "present", PATH_ARGS),
    arguments(FOLDER_COLLISION, "exists", PATH_ARGS),
    arguments(PATH_TOO_LONG, "tooLong", TOO_LONG_ARGS),
    arguments(FOLDER_NOT_WRITABLE, "notWritable", PATH_ARGS),
    arguments(FOLDER_NOT_WRITABLE, "executableNotWritable", PATH_ARGS),
    arguments(FOLDER_IGNORES_CASE, "ignoresCase", PATH_ARGS),
    arguments(FOLDER_NOEXEC, "noexec", PATH_ARGS),
    arguments(SPACE_INSUFFICIENT, "space", SPACE_ARGS),
    arguments(SPACE_RAN_OUT, "io", IO_ARGS),
    arguments(SPACE_RAN_OUT, "embed", PATH_ARGS),
    arguments(SPACE_RAN_OUT, "rehash", PATH_ARGS),
    arguments(FOLDER_CLOUD_SYNCED, "cloudSynced", PATH_ARGS),
    arguments(FOLDER_PROTECTED, "protected", PROTECTED_ARGS),
    arguments(
        FOLDER_NON_ASCII_OLD_WINDOWS,
        "nonAsciiOldWindows",
        WINDOWS_BUILD_ARGS,
    ),
    arguments(EXPANSION_SHADOWED, "legendsCopy", LEGENDS_COPY_ARGS),
    arguments(IO_FAILED, "io", IO_ARGS),
    arguments(IO_FAILED, "link", PATH_ARGS),
    arguments(
        IO_FAILED,
        "tooLarge",
        &[("path", ArgType::Path), ("limit", ArgType::Bytes)],
    ),
    arguments(IO_FAILED, "json", PATH_ARGS),
    arguments(IO_FAILED, "notRoot", NAME_ARGS),
    arguments(IO_FAILED, "noStateFolder", PATH_ARGS),
    arguments(IO_FAILED, "embed", PATH_ARGS),
    arguments(IO_FAILED, "rehash", PATH_ARGS),
    arguments(IO_FAILED, "otherVolume", PATH_ARGS),
    arguments(IO_FAILED, "unreadable", PATH_ARGS),
    arguments(
        PAYLOAD_DAMAGED,
        "tooLarge",
        &[("count", ArgType::Count), ("bytes", ArgType::Bytes)],
    ),
    arguments(PAYLOAD_DAMAGED, "encrypted", FILE_NAME_ARGS),
    arguments(
        PAYLOAD_DAMAGED,
        "method",
        &[("name", ArgType::Path), ("method", ArgType::Count)],
    ),
    arguments(PAYLOAD_DAMAGED, "dataDescriptor", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "name", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "directory", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "link", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "duplicate", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "conflict", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "unknownRoot", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "fileRoot", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "folderRoot", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "platformRoot", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "dataNotJson", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "incomplete", FILE_NAME_ARGS),
    arguments(
        PAYLOAD_DAMAGED,
        "buildInfoTooLarge",
        &[("bytes", ArgType::Bytes)],
    ),
    arguments(PAYLOAD_DAMAGED, "version", &[("text", ArgType::Text)]),
    arguments(PAYLOAD_DAMAGED, "platform", &[("text", ArgType::Text)]),
    arguments(PAYLOAD_DAMAGED, "executable", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "digest", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "inventory", FILE_NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "damaged", FILE_NAME_ARGS),
    arguments(
        PAYLOAD_DAMAGED,
        "otherPlatform",
        &[("platform", ArgType::Platform)],
    ),
    arguments(
        PAYLOAD_DAMAGED,
        "otherVersion",
        &[("found", ArgType::Version), ("expected", ArgType::Version)],
    ),
    arguments(PAYLOAD_DAMAGED, "tableLength", &[("len", ArgType::Bytes)]),
    arguments(PAYLOAD_DAMAGED, "schema", &[("found", ArgType::Count)]),
    arguments(
        PAYLOAD_DAMAGED,
        "programLength",
        &[("recorded", ArgType::Bytes), ("actual", ArgType::Bytes)],
    ),
    arguments(PAYLOAD_DAMAGED, "sectionName", NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "sectionDigestText", NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "sectionTooLarge", NAME_ARGS),
    arguments(
        PAYLOAD_DAMAGED,
        "sectionPlace",
        &[
            ("name", ArgType::Text),
            ("offset", ArgType::Bytes),
            ("size", ArgType::Bytes),
        ],
    ),
    arguments(PAYLOAD_DAMAGED, "sectionDigest", NAME_ARGS),
    arguments(PAYLOAD_DAMAGED, "missingSection", NAME_ARGS),
    arguments(
        PAYLOAD_DAMAGED,
        "journalTooLarge",
        &[("limit", ArgType::Bytes)],
    ),
    arguments(
        INSTALL_RECEIPT_INVALID,
        "disagrees",
        &[("field", ArgType::Text)],
    ),
    arguments(INSTALL_RECEIPT_INVALID, "installedNames", FILE_NAME_ARGS),
    arguments(
        INSTALL_OTHER_PLATFORM,
        "otherPlatform",
        &[("platform", ArgType::Platform)],
    ),
    arguments(
        GAME_MISSING,
        "gameMissing",
        &[("executable", ArgType::Path)],
    ),
    arguments(LAUNCHER_OLDER, "olderLauncher", OLDER_ARGS),
    arguments(LAUNCHER_OLDER, "recoverUpdate", OLDER_ARGS),
    arguments(
        NET_FAILED,
        "status",
        &[("status", ArgType::Count), ("url", ArgType::Text)],
    ),
    arguments(NET_FAILED, "redirects", &[("url", ArgType::Text)]),
    arguments(NET_FAILED, "assetList", &[("tag", ArgType::Text)]),
    arguments(
        NET_RATE_LIMITED,
        "rateLimited",
        &[("until", ArgType::Time), ("resetAt", ArgType::Count)],
    ),
    arguments(
        NET_UNTRUSTED_HOST,
        "untrustedHost",
        &[("url", ArgType::Text)],
    ),
    arguments(
        RELEASE_INCOMPLETE,
        "incomplete",
        &[("asset", ArgType::Path)],
    ),
    arguments(RELEASE_INCOMPLETE, "ambiguous", &[("asset", ArgType::Path)]),
    arguments(
        RELEASE_INCOMPLETE,
        "checksumMismatch",
        &[("asset", ArgType::Path)],
    ),
    arguments(DOWNLOAD_CORRUPT, "oversize", &[("asset", ArgType::Path)]),
    arguments(DOWNLOAD_CORRUPT, "corrupt", &[("asset", ArgType::Path)]),
    arguments(UPDATE_UNOWNED_FILE, "unowned", FILE_NAME_ARGS),
    arguments(
        UPDATE_OWNED_FILE_CHANGED,
        "ownedFileChanged",
        FILE_NAME_ARGS,
    ),
    arguments(
        UPDATE_CASE_CHANGE,
        "caseChange",
        &[("old", ArgType::Path), ("new", ArgType::Path)],
    ),
    arguments(
        RECOVER_FAILED,
        "changed",
        &[("name", ArgType::Path), ("path", ArgType::Path)],
    ),
    arguments(EXPANSION_ABSENT, "absent", PATH_ARGS),
    arguments(EXPANSION_FOREIGN, "foreign", PATH_ARGS),
    arguments(EXPANSION_PLAYER_FILES_INSIDE, "dumpInside", PATH_ARGS),
    arguments(EXPANSION_PLAYER_FILES_INSIDE, "savesInside", PATH_ARGS),
    arguments(EXPANSION_PLAYER_FILES_INSIDE, "settingsUnread", PATH_ARGS),
    arguments(
        SOURCE_WRONG_SLOT,
        "wrongSlot",
        &[("wanted", ArgType::Console), ("found", ArgType::Console)],
    ),
    arguments(
        SOURCE_WRONG_SLOT,
        "unknownConsole",
        &[("wanted", ArgType::Console)],
    ),
    arguments(
        SOURCE_UNSUPPORTED_CONTAINER,
        "unsupportedContainer",
        &[("container", ArgType::Container)],
    ),
    arguments(
        SOURCE_DAMAGED,
        "tooManyTracks",
        &[("tracks", ArgType::Count)],
    ),
    arguments(DUMP_HASH_MISMATCH, "changed", PATH_ARGS),
    arguments(DUMP_HASH_MISMATCH, "fingerprintMissing", PATH_ARGS),
    arguments(DUMP_HASH_MISMATCH, "fingerprintUnexpected", PATH_ARGS),
    arguments(DUMP_HASH_MISMATCH, "fingerprintDigest", PATH_ARGS),
    arguments(EXPANSION_DAMAGED, "damaged", &[("damage", ArgType::Count)]),
    arguments(EXPANSION_DAMAGED, "manifest", PATH_ARGS),
    arguments(EXPANSION_DAMAGED, "tooLarge", PATH_ARGS),
    arguments(
        EXPANSION_SPACE_FOR_REPAIR,
        "spaceForRepair",
        &[
            ("needed", ArgType::Bytes),
            ("available", ArgType::Bytes),
            ("freed", ArgType::Bytes),
        ],
    ),
    arguments(EXPANSION_IN_USE, "inUse", PATH_ARGS),
    arguments(INTERNAL, "planUnknown", &[("plan", ArgType::Text)]),
    arguments(INTERNAL, "jobUnknown", &[("job", ArgType::Text)]),
    arguments(INTERNAL, "notRecoverable", PATH_ARGS),
    arguments(INTERNAL, "pathNotGiven", PATH_ARGS),
    arguments(INTERNAL, "pathRefused", &[("given", ArgType::Path)]),
    arguments(
        INTERNAL,
        "notesUnavailable",
        &[("version", ArgType::Version)],
    ),
    arguments(INTERNAL, "noGameLog", &[("folder", ArgType::Path)]),
    arguments(INTERNAL, "linkUnknown", &[("id", ArgType::Text)]),
    arguments(INTERNAL, "stateUnknown", &[("id", ArgType::Text)]),
    arguments(INTERNAL, "textSize", &[("given", ArgType::Count)]),
];

/// Each argument a code's words may receive under its rule, including optional values.
pub fn arg_types(code: &str, rule: &str) -> &'static [(&'static str, ArgType)] {
    ARGUMENT_SCHEMAS
        .iter()
        .find(|schema| schema.code == code && schema.rule == rule)
        .map_or(&[], |schema| schema.args)
}

/// Arguments every refusal of a code supplies, safe for words shared by all of its rules.
pub(crate) fn common_arg_types(code: &str) -> &'static [(&'static str, ArgType)] {
    let rule = match code {
        SYSTEM_UNSUPPORTED => "unsupported",
        FOLDER_NOT_DIRECTORY => "notDirectory",
        FOLDER_LINKS => "links",
        FOLDER_INSIDE_INSTALLATION => "insideInstallation",
        PATH_TOO_LONG => "tooLong",
        FOLDER_NOT_WRITABLE => "notWritable",
        FOLDER_IGNORES_CASE => "ignoresCase",
        FOLDER_NOEXEC => "noexec",
        SPACE_INSUFFICIENT => "space",
        FOLDER_CLOUD_SYNCED => "cloudSynced",
        FOLDER_PROTECTED => "protected",
        FOLDER_NON_ASCII_OLD_WINDOWS => "nonAsciiOldWindows",
        EXPANSION_SHADOWED => "legendsCopy",
        INSTALL_OTHER_PLATFORM => "otherPlatform",
        LAUNCHER_OLDER => "olderLauncher",
        NET_RATE_LIMITED => return &arg_types(code, "rateLimited")[..1],
        NET_UNTRUSTED_HOST => "untrustedHost",
        DOWNLOAD_CORRUPT => "corrupt",
        UPDATE_UNOWNED_FILE => "unowned",
        UPDATE_OWNED_FILE_CHANGED => "ownedFileChanged",
        UPDATE_CASE_CHANGE => "caseChange",
        EXPANSION_ABSENT => "absent",
        EXPANSION_FOREIGN => "foreign",
        EXPANSION_PLAYER_FILES_INSIDE => "dumpInside",
        EXPANSION_SPACE_FOR_REPAIR => "spaceForRepair",
        SOURCE_WRONG_SLOT => "unknownConsole",
        _ => return &[],
    };
    arg_types(code, rule)
}

/// Notices use their rule's words independently of the failure code carried beside them.
pub(crate) const NOTICE_ARGUMENT_SCHEMAS: &[ArgumentSchema] = &[
    arguments(FOLDER_CLOUD_SYNCED, "cloudSynced", PATH_ARGS),
    arguments(FOLDER_PROTECTED, "protected", PROTECTED_ARGS),
    arguments(
        FOLDER_NON_ASCII_OLD_WINDOWS,
        "nonAsciiOldWindows",
        WINDOWS_BUILD_ARGS,
    ),
    arguments(EXPANSION_SHADOWED, "legendsCopy", LEGENDS_COPY_ARGS),
    arguments(
        GAME_PROBE_FAILED,
        "probeFailed",
        &[
            ("status", ArgType::Count),
            ("firstLine", ArgType::Text),
            ("stderrTail", ArgType::Text),
            ("startError", ArgType::Text),
        ],
    ),
    arguments(IO_FAILED, "notRecorded", &[]),
    arguments(IO_FAILED, "cleanupLeft", &[]),
    arguments(
        EXPANSION_SHADOWED,
        "shadowed",
        &[
            ("levels", ArgType::Path),
            ("place", ArgType::Place),
            ("maps", ArgType::Count),
        ],
    ),
    arguments(IO_FAILED, "textSizeNotKept", &[]),
];

/// Each argument a notice's own words may receive, including optional probe details.
pub fn notice_arg_types(rule: &str) -> &'static [(&'static str, ArgType)] {
    NOTICE_ARGUMENT_SCHEMAS
        .iter()
        .find(|schema| schema.rule == rule)
        .map_or(&[], |schema| schema.args)
}

// Each match below names every variant rather than ending in a wildcard, so that a refusal added
// later does not build until it is given its code on purpose: what the page does next goes by it.

/// The code a refusal of a runtime zip reports. A cancel has none, and the system's failure to read
/// the archive or to write a copy of a file is `io.failed`. A refusal of the launcher file's
/// sections, which carry the runtime, reports what [`sections`] gives it. Any other refusal is
/// `payload.damaged`.
pub fn payload(error: &PayloadError) -> Report {
    match error {
        PayloadError::Cancelled => Report::Cancelled,
        PayloadError::Io(_) => Report::Error(IO_FAILED),
        PayloadError::Sections(error) => sections(error),
        PayloadError::Archive
        | PayloadError::Zip64
        | PayloadError::Rows { .. }
        | PayloadError::TooManyEntries { .. }
        | PayloadError::TooLarge { .. }
        | PayloadError::Encrypted { .. }
        | PayloadError::Method { .. }
        | PayloadError::DataDescriptor { .. }
        | PayloadError::LocalHeader { .. }
        | PayloadError::Name { .. }
        | PayloadError::Directory { .. }
        | PayloadError::Link { .. }
        | PayloadError::Duplicate { .. }
        | PayloadError::Conflict { .. }
        | PayloadError::UnknownRoot { .. }
        | PayloadError::FileAsFolder { .. }
        | PayloadError::FolderAsFile { .. }
        | PayloadError::PlatformRoot { .. }
        | PayloadError::DataNotJson { .. }
        | PayloadError::Missing { .. }
        | PayloadError::BuildInfoTooLarge { .. }
        | PayloadError::BuildInfo { .. }
        | PayloadError::Version { .. }
        | PayloadError::Platform { .. }
        | PayloadError::Executable { .. }
        | PayloadError::Digest { .. }
        | PayloadError::Inventory { .. }
        | PayloadError::VersionFile
        | PayloadError::Damaged { .. }
        | PayloadError::OtherPlatform { .. }
        | PayloadError::OtherVersion { .. } => Report::Error(PAYLOAD_DAMAGED),
    }
}

/// The code a refusal of the launcher file's sections reports. A cancel has none, and the system's
/// failure to read the file is `io.failed`; a copy of the file that could not be written reports
/// what the system answered the write. A file that breaks the sections' rules is
/// `payload.damaged`, since the runtime it carries is then damaged too.
pub fn sections(error: &SectionsError) -> Report {
    match error {
        SectionsError::Cancelled => Report::Cancelled,
        SectionsError::Io(_) => Report::Error(IO_FAILED),
        SectionsError::Write(source) => Report::Error(written(source)),
        SectionsError::UnknownProgram
        | SectionsError::PeHeaders { .. }
        | SectionsError::ElfHeaders { .. }
        | SectionsError::CertificatesUnaligned
        | SectionsError::CertificatesNotAtEnd
        | SectionsError::CertificatesInsideImage
        | SectionsError::TableLength { .. }
        | SectionsError::TableHash
        | SectionsError::TableJson { .. }
        | SectionsError::Schema { .. }
        | SectionsError::ProgramLength { .. }
        | SectionsError::SectionName { .. }
        | SectionsError::SectionDigestText { .. }
        | SectionsError::SectionTooLarge { .. }
        | SectionsError::SectionPlace { .. }
        | SectionsError::TableNotAfterSections
        | SectionsError::SectionDigest { .. }
        | SectionsError::MissingSection { .. }
        | SectionsError::NoSections => Report::Error(PAYLOAD_DAMAGED),
    }
}

/// The code a refusal of an installation's receipt, or of the files it pins, reports: a receipt
/// that cannot be read and one that disagrees with the files are both `install.receiptInvalid`.
pub fn receipt(error: &ReceiptError) -> &'static str {
    match error {
        ReceiptError::Links { .. } => FOLDER_LINKS,
        ReceiptError::Unreadable { .. } | ReceiptError::Disagrees { .. } => INSTALL_RECEIPT_INVALID,
        ReceiptError::OtherPlatform { .. } => INSTALL_OTHER_PLATFORM,
        ReceiptError::GameMissing { .. } => GAME_MISSING,
        ReceiptError::Io { .. } => IO_FAILED,
    }
}

/// The code a refusal of a folder as an installation's reports: an absent folder, like a file, is
/// `folder.notDirectory`.
pub fn folder(error: &FolderError) -> &'static str {
    match error {
        FolderError::Links { .. } => FOLDER_LINKS,
        FolderError::NotDirectory { .. } | FolderError::Absent { .. } => FOLDER_NOT_DIRECTORY,
        FolderError::Io { .. } => IO_FAILED,
    }
}

/// The code of what refuses an install into a folder. A path that holds one of the names by which
/// the launcher knows another installer's installation is `folder.otherInstaller`, as a folder
/// that holds such an installation is, since the launcher writes none of those names; a path with
/// nothing on it there, its drive included, is `folder.notDirectory`, as one that leads to a file
/// is; and a volume found too small before anything is written is `space.insufficient`, where a
/// write that found no room is `space.ranOut`. A system that runs the launcher only by emulating
/// it, which a plan lists among the folder's findings, is `system.unsupported`.
pub fn blocker(blocker: &Blocker) -> &'static str {
    match blocker {
        Blocker::Unsupported { .. } => SYSTEM_UNSUPPORTED,
        Blocker::ReservedName { .. } | Blocker::OtherInstaller { .. } => FOLDER_OTHER_INSTALLER,
        Blocker::Unreachable { .. } | Blocker::NotDirectory { .. } => FOLDER_NOT_DIRECTORY,
        Blocker::Links { .. } => FOLDER_LINKS,
        Blocker::InsideInstallation { .. } => FOLDER_INSIDE_INSTALLATION,
        Blocker::Collision { .. } => FOLDER_COLLISION,
        Blocker::TooLong { .. } => PATH_TOO_LONG,
        Blocker::NotWritable { .. } => FOLDER_NOT_WRITABLE,
        Blocker::IgnoresCase { .. } => FOLDER_IGNORES_CASE,
        Blocker::Noexec { .. } => FOLDER_NOEXEC,
        Blocker::Space { .. } => SPACE_INSUFFICIENT,
    }
}

/// The code of what a player is warned of in a folder an install may still go into: one that a
/// cloud provider keeps in sync, one in a known folder that Controlled Folder Access may guard, a
/// path that is not ASCII on a Windows build before 1903, and a Legends copy the game installed
/// there would find.
pub fn warning(warning: &Warning) -> &'static str {
    match warning {
        Warning::CloudSynced { .. } => FOLDER_CLOUD_SYNCED,
        Warning::Protected { .. } => FOLDER_PROTECTED,
        Warning::NonAsciiOldWindows { .. } => FOLDER_NON_ASCII_OLD_WINDOWS,
        Warning::LegendsCopy { .. } => EXPANSION_SHADOWED,
    }
}

/// The code a failure to judge a folder reports. The system's refusal to look at the folder, at
/// an entry on its path or in it, or at its volume is `io.failed` whatever it answered, since a
/// look writes nothing. A failure of the folder probe, or of a look at the path through the
/// launcher's file operations, reports what [`files`] gives it, so a probe that found no room
/// for its entry is `space.ranOut`.
pub fn destination(error: &DestinationError) -> &'static str {
    match error {
        DestinationError::Io { .. } => IO_FAILED,
        DestinationError::Files(error) => files(error),
    }
}

/// The code a refusal of an installation's lock reports. `lock.busy` is a hold rather than a
/// failure: the job can wait for the one that holds the lock. A missing state folder is
/// `io.failed`, like any failure to open or lock the lock file.
pub fn lock(error: &LockError) -> &'static str {
    match error {
        LockError::Busy => LOCK_BUSY,
        LockError::Links { .. } => FOLDER_LINKS,
        LockError::NoStateFolder { .. } | LockError::Io { .. } => IO_FAILED,
    }
}

/// The code a refusal to change an installation's game reports. `game.running` is a hold rather
/// than a failure: the job can wait for the game to end.
pub fn game_use(error: &GameUseError) -> &'static str {
    match error {
        GameUseError::Running => GAME_RUNNING,
        GameUseError::Missing => GAME_MISSING,
        GameUseError::NotWritable { .. } => FOLDER_NOT_WRITABLE,
        GameUseError::Io { .. } => IO_FAILED,
    }
}

/// What a version probe of the game that did not answer reports: a probe asked to stop ends its
/// job as cancelled, and every other failure, whatever stopped it, is `game.probeFailed`.
pub fn game_start(error: &GameStartError) -> Report {
    match error {
        GameStartError::Cancelled => Report::Cancelled,
        GameStartError::NotAbsolute
        | GameStartError::Start(_)
        | GameStartError::TimedOut
        | GameStartError::Io(_) => Report::Error(GAME_PROBE_FAILED),
    }
}

/// The code of a failed Play request: the receipt's own refusal, a missing program, or the
/// system's refusal to start it. A Play request is distinct from the staged version probe.
pub fn launch(error: &LaunchError) -> &'static str {
    match error {
        LaunchError::Receipt(error) => receipt(error),
        LaunchError::Missing { .. } => GAME_MISSING,
        LaunchError::Start(_) => GAME_START_FAILED,
    }
}

/// Only an unexpected end needs a problem; an ordinary exit returns to the installation.
pub fn game_exit(exit: &GameExit) -> Option<&'static str> {
    exit.unexpected.then_some(GAME_EXITED_UNEXPECTEDLY)
}

/// Invalid requests are internal problems; bundled runtime and preferences refusals keep their codes.
pub fn session(error: &SessionError) -> Report {
    match error {
        SessionError::JobRunning
        | SessionError::NotChecking
        | SessionError::Checking
        | SessionError::JobUnknown { .. }
        | SessionError::PlanUnknown { .. }
        | SessionError::NotRecoverable { .. }
        | SessionError::PathRefused { .. }
        | SessionError::PathNotGiven { .. }
        | SessionError::NotChangeable { .. }
        | SessionError::NoGameLog { .. }
        | SessionError::LinkUnknown { .. }
        | SessionError::StateUnknown { .. }
        | SessionError::TextSize { .. }
        | SessionError::NotOffered
        | SessionError::NoUpdate
        | SessionError::NotesUnavailable { .. }
        | SessionError::DefaultFolderUnavailable(_)
        | SessionError::Panicked { .. } => Report::Error(INTERNAL),
        SessionError::NoRuntime => Report::Error(PAYLOAD_DAMAGED),
        SessionError::WrongSlot { .. } => Report::Error(SOURCE_WRONG_SLOT),
        SessionError::Prefs(error) => prefs(error),
    }
}

/// What a refused change of an installation's launch settings reports: the lock's refusal what
/// [`lock`] gives it, `lock.busy` while a job holds the installation among it; a receipt that cannot
/// be read what [`receipt`] gives it; a later launcher's stamp, on the receipt or on the file,
/// `state.newerLauncher`; and the file's own read or write what [`files`] gives it, so a file over
/// its bound is `io.failed`.
pub fn launch_settings(error: &LaunchSettingsError) -> Report {
    Report::Error(match error {
        LaunchSettingsError::Lock(error) => lock(error),
        LaunchSettingsError::Receipt(error) => receipt(error),
        LaunchSettingsError::NewerLauncher { .. } => STATE_NEWER_LAUNCHER,
        LaunchSettingsError::Files(error) => files(error),
    })
}

/// A refused launcher start keeps a link's evidence; a missing copy is no longer offered.
pub fn installed_launcher(error: &io::Error) -> &'static str {
    if let Some(error) = error
        .get_ref()
        .and_then(|source| source.downcast_ref::<FilesError>())
    {
        chosen_file(error)
    } else if error.kind() == io::ErrorKind::NotFound {
        INTERNAL
    } else {
        IO_FAILED
    }
}

/// Native window and opener failures have no installation operation to classify more narrowly.
pub(crate) fn io(_error: &io::Error) -> &'static str {
    IO_FAILED
}

/// What a fresh install's failure reports, whether planning or the job met it. A cancel has none.
/// A finding that refuses the install reports what [`blocker`] gives it, so that a link on the
/// folder chosen, or on a folder above it, is `folder.links` wherever the install met it. A failure
/// to judge the folder reports what [`destination`] gives it, a reader's what [`media`] gives it,
/// the launcher file's what [`sections`] gives it, the lock's what [`lock`] gives it, and a file
/// operation's what [`files`] gives it, so that a link among what the install made, in its staging,
/// is `io.failed`. A refused runtime reports what [`payload`] gives it, but for a staged copy of
/// one of its files that could not be written, which reports what the system answered the write,
/// as the install's own writes do: `space.ranOut` when the disk was full or the quota spent, else
/// `io.failed`. A disc icon that is no TPL the launcher decodes reports what [`media`] gives it, a
/// frame that is no icon's is `source.damaged`, and the system's refusal to set the icon into the
/// game's executable, which rewrites it, or to read it back and write it through to its disk,
/// reports what the system answered as the install's own writes do. A disc whose files do not
/// match the fingerprints the install is held to, by their names or their bytes, is
/// `dump.hashMismatch`. A record of installations that would not take the folder is `io.failed`.
pub fn install(error: &InstallError) -> Report {
    match error {
        InstallError::Cancelled => Report::Cancelled,
        InstallError::Blocked(finding) => Report::Error(blocker(finding)),
        InstallError::Destination(error) => Report::Error(destination(error)),
        InstallError::Image(error) => media(error),
        InstallError::Fingerprint { .. } => Report::Error(DUMP_HASH_MISMATCH),
        InstallError::Icon(error) => icon(error),
        InstallError::Runtime(PayloadError::Io(source)) => Report::Error(written(source)),
        InstallError::Runtime(error) => payload(error),
        InstallError::Launcher(error) => sections(error),
        InstallError::Lock(error) => Report::Error(lock(error)),
        InstallError::Files(error) => Report::Error(files(error)),
        InstallError::Io { source, .. } => Report::Error(written(source)),
        InstallError::Record { .. } => Report::Error(IO_FAILED),
    }
}

/// What a failure to recover an unfinished install reports: always a problem, since a recovery is
/// never cancelled, and whatever stopped it, its journal is left for the next start. The lock's
/// refusal reports what [`lock`] gives it, `lock.busy` among it, a hold: the recovery can wait for
/// the job that holds the lock; a link its look finds before it changes anything, on the folder's
/// path, at the state folder, the journal folder, a journal or the receipt, is `folder.links`
/// however the recovery met it, as the lock and an inspection report one there. A later
/// launcher's state is `state.newerLauncher`, a journal that cannot be read `journal.unreadable`,
/// and a journal that does not match what the folder holds `recover.failed`. A file operation's
/// failure reports what [`files`] gives it, a link in the staging among it, and the system's
/// refusal to look at the folder is `io.failed` whatever it answered, since a look writes nothing.
pub fn recovery(error: &RecoveryError) -> Report {
    Report::Error(match error {
        RecoveryError::Lock(error) => lock(error),
        RecoveryError::NewerLauncher => STATE_NEWER_LAUNCHER,
        RecoveryError::JournalUnreadable { .. } => JOURNAL_UNREADABLE,
        RecoveryError::Inconsistent { .. } => RECOVER_FAILED,
        RecoveryError::Files(error) => files(error),
        RecoveryError::Io { .. } => IO_FAILED,
    })
}

/// What a failure to recover the jobs left in a folder reports, an update's as well as a fresh
/// install's. A recovery asked to stop, which only a hold lets it be, has none, and whatever
/// stopped it, every journal it did not finish with is left for the next start. The lock's refusal
/// reports what [`lock`] gives it, and a look at whether the game runs what [`game_use`] gives it,
/// `game.running` among it, a hold: the recovery can wait for the game to close. A later
/// launcher's state is `state.newerLauncher`, and a launcher older than the installation
/// `launcher.older`. The fresh install's part reports what [`recovery`] gives it. An update's
/// journal that cannot be read is `journal.unreadable`, and one that does not match what the
/// folder holds `recover.failed`. An expansion's part never fails the recovery: what it left is
/// that expansion's, and reports what [`expansion_refusal`] gives it. A file operation's failure
/// reports what [`files`] gives it, and the system's refusal to look at the folder, or to move
/// what the update moved, is `io.failed` whatever it answered.
pub fn recover(error: &RecoverError) -> Report {
    match error {
        RecoverError::Cancelled => Report::Cancelled,
        RecoverError::Lock(error) => Report::Error(lock(error)),
        RecoverError::Game(error) => Report::Error(game_use(error)),
        RecoverError::NewerLauncher => Report::Error(STATE_NEWER_LAUNCHER),
        RecoverError::OlderLauncher { .. } => Report::Error(LAUNCHER_OLDER),
        RecoverError::Install(error) => recovery(error),
        RecoverError::UpdateJournalUnreadable { .. } => Report::Error(JOURNAL_UNREADABLE),
        RecoverError::UpdateInconsistent { .. } => Report::Error(RECOVER_FAILED),
        RecoverError::Files(error) => Report::Error(files(error)),
        RecoverError::Io { .. } => Report::Error(IO_FAILED),
    }
}

/// The code of what went wrong in an install that stands: a staged game that did not answer when
/// asked for its version is `game.probeFailed`, and a record of installations that would not take
/// the installation, like a cleanup that stopped part-way, which the next start finishes, is
/// `io.failed`.
pub fn notice(notice: &InstallNotice) -> &'static str {
    match notice {
        InstallNotice::ProbeFailed { .. } => GAME_PROBE_FAILED,
        InstallNotice::NotRecorded { .. } | InstallNotice::CleanupLeft { .. } => IO_FAILED,
    }
}

/// The code of what went wrong in an update that stands: a staged game that did not answer when
/// asked for its version, as the installed one did not either, is `game.probeFailed`, and a
/// cleanup that stopped part-way, which the next start finishes, is `io.failed`.
pub fn update_notice(notice: &UpdateNotice) -> &'static str {
    match notice {
        UpdateNotice::ProbeFailed { .. } => GAME_PROBE_FAILED,
        UpdateNotice::CleanupLeft { .. } => IO_FAILED,
    }
}

/// The code of the problem a folder's state shows, or `None` when the state is no problem: a folder
/// to install into, a job to recover, or an installation the launcher made and may change.
pub fn state(state: FolderState) -> Option<&'static str> {
    match state {
        FolderState::Absent
        | FolderState::Empty
        | FolderState::NotInstalled
        | FolderState::Pending
        | FolderState::Installed => None,
        FolderState::NotDirectory => Some(FOLDER_NOT_DIRECTORY),
        FolderState::Links => Some(FOLDER_LINKS),
        FolderState::Unreadable => Some(IO_FAILED),
        FolderState::JournalUnreadable => Some(JOURNAL_UNREADABLE),
        FolderState::OtherInstaller => Some(FOLDER_OTHER_INSTALLER),
        FolderState::ReceiptInvalid => Some(INSTALL_RECEIPT_INVALID),
        FolderState::OtherPlatform => Some(INSTALL_OTHER_PLATFORM),
        FolderState::GameMissing => Some(GAME_MISSING),
        FolderState::NewerLauncher => Some(STATE_NEWER_LAUNCHER),
    }
}

/// The code of the token or user the window refuses to start under.
pub fn refusal(refusal: Refusal) -> &'static str {
    match refusal {
        Refusal::Elevated => ELEVATED_REFUSED,
        Refusal::Root => ROOT_REFUSED,
    }
}

/// The code of what prevents the window from starting, including its host and runtime checks.
pub fn start_refusal(refused: &StartRefusal) -> &'static str {
    match refused {
        StartRefusal::Privilege(privilege) => refusal(*privilege),
        StartRefusal::Unsupported(_) => SYSTEM_UNSUPPORTED,
        StartRefusal::WebviewMissing { .. } => WEBVIEW_MISSING,
        StartRefusal::WebviewTooOld { .. } => WEBVIEW_TOO_OLD,
        StartRefusal::WindowFailed { .. } => WINDOW_FAILED_TO_START,
    }
}

/// The code a failure to read a dump reports. A cancel has none. The system's failure to read the
/// dump is `io.failed`, and so is a reader's refusal of a dump path before it opens anything
/// there, one that names no file or where what is there is no regular file. A disc file's copy
/// whose writer would not take its bytes is `space.ranOut` when the writer found no room, else
/// `io.failed`. A dump that breaks a rule of its format reports that rule's code: one with a part
/// that is not there is `source.incomplete`, one in a container the launcher does not read
/// `source.unsupportedContainer`, a disc of another game `source.otherGame`, one of another region
/// or revision of the game `source.otherRevision`, and a file that is no dump the launcher knows
/// `source.unrecognized`. Any other broken rule is `source.damaged`, a disc icon's included.
pub fn media(error: &MediaError) -> Report {
    match error {
        MediaError::Cancelled => Report::Cancelled,
        MediaError::Io { .. } => Report::Error(IO_FAILED),
        MediaError::Write { source, .. } => Report::Error(written(source)),
        MediaError::Rom { rule, .. } => Report::Error(rom_rule(*rule)),
        MediaError::Disc { rule, .. } => Report::Error(disc_rule(*rule)),
        MediaError::GameCube { rule, .. } => Report::Error(gamecube_rule(*rule)),
        MediaError::Tpl { rule, .. } => Report::Error(tpl_rule(*rule)),
    }
}

/// The code a dump refused for its container or its identity reports.
pub fn dump_refusal(refusal: DumpRefusal) -> &'static str {
    match refusal {
        DumpRefusal::OtherGame => SOURCE_OTHER_GAME,
        DumpRefusal::OtherRevision => SOURCE_OTHER_REVISION,
        DumpRefusal::HashMismatch => DUMP_HASH_MISMATCH,
        DumpRefusal::UnsupportedContainer => SOURCE_UNSUPPORTED_CONTAINER,
        DumpRefusal::Cdi => DUMP_DC_CDI,
        DumpRefusal::Archive => SOURCE_ARCHIVE,
        DumpRefusal::Unrecognized => SOURCE_UNRECOGNIZED,
    }
}

/// The code a refusal of one of the launcher's file operations reports, such as making a staging
/// and writing into it. A name taken where a staged root was to go is `folder.collision`, and a
/// write that found the disk full or the quota spent is `space.ranOut`. A link is `io.failed`: a
/// file operation meets one in what a job makes or writes once it has looked, in its staging or
/// at a file it writes, so something else put it there since; a link the job's own look finds, on
/// a path the player or a developer chose or in what the launcher reads of an installation, is
/// `folder.links`, which that job reports itself. Any other refusal is `io.failed`.
pub fn files(error: &FilesError) -> &'static str {
    match error {
        FilesError::Io { source, .. } => written(source),
        FilesError::Exists { .. } => FOLDER_COLLISION,
        FilesError::Link { .. }
        | FilesError::TooLarge { .. }
        | FilesError::Json { .. }
        | FilesError::NotRoot { .. } => IO_FAILED,
    }
}

/// A preferences lock that stayed busy is `io.failed`; other refusals keep the file operation's
/// code. A later launcher's preferences are read-only and produce no error.
pub fn prefs(error: &PrefsError) -> Report {
    Report::Error(match error {
        PrefsError::Busy => IO_FAILED,
        PrefsError::Files(error) => files(error),
    })
}

/// The code a refusal to read a file the player or a developer chose reports: a link on its path,
/// which the read's own look finds, is `folder.links`, and every other refusal what [`files`]
/// gives.
pub fn chosen_file(error: &FilesError) -> &'static str {
    match error {
        FilesError::Link { .. } => FOLDER_LINKS,
        FilesError::Io { .. }
        | FilesError::TooLarge { .. }
        | FilesError::Json { .. }
        | FilesError::Exists { .. }
        | FilesError::NotRoot { .. } => files(error),
    }
}

/// The code an extraction's failure reports. A cancel has none. A reader's failure reports what
/// [`media`] gives it, the staging's what [`files`] gives it, and a dump an installation's trust
/// does not name what [`dump_refusal`] gives its refusal. Writing or reading back a staged file is
/// `space.ranOut` when the disk was full or the quota spent, else `io.failed`. A dump whose tree
/// would break a rule that keeps it one tree on every system, or whose native table is missing,
/// too large or cut short, is `source.damaged`; a disc whose files do not match the fingerprints
/// the trust holds, or that gave other bytes to be written than to be checked, is
/// `dump.hashMismatch`.
pub fn extract(error: &ExtractError) -> Report {
    match error {
        ExtractError::Cancelled => Report::Cancelled,
        ExtractError::Media(error) => media(error),
        ExtractError::Files(error) => Report::Error(files(error)),
        ExtractError::Io { source, .. } => Report::Error(written(source)),
        ExtractError::Tree { .. } | ExtractError::Native { .. } => Report::Error(SOURCE_DAMAGED),
        ExtractError::Fingerprint { .. } | ExtractError::Changed { .. } => {
            Report::Error(DUMP_HASH_MISMATCH)
        }
        ExtractError::Refused { refusal } => Report::Error(dump_refusal(*refusal)),
    }
}

/// The code an extraction into a new folder reports. An output that ends in no folder name the
/// launcher takes, or whose folder is not there or is no folder, is `folder.notDirectory`; one
/// that is there already `folder.collision`; one with a link on its path `folder.links`; one in an
/// installation, or in a folder being made into one, `folder.insideInstallation`, and one in an
/// installation another installer made `folder.otherInstaller`; and a failure to look at its
/// path, or at what a folder above it holds, `io.failed`. A dump for another console than the
/// expansion's is `source.wrongSlot`, and one refused for its container reports what
/// [`dump_refusal`] gives the refusal. A reader's failure reports what [`media`] gives it, the
/// extraction's what [`extract`] gives it, and the staging's what [`files`] gives it.
pub fn extraction(error: &ExtractionError) -> Report {
    match error {
        ExtractionError::OutputName { .. } | ExtractionError::OutputParent { .. } => {
            Report::Error(FOLDER_NOT_DIRECTORY)
        }
        ExtractionError::OutputExists { .. } => Report::Error(FOLDER_COLLISION),
        ExtractionError::OutputLinks { .. } => Report::Error(FOLDER_LINKS),
        ExtractionError::InsideInstallation { .. } => Report::Error(FOLDER_INSIDE_INSTALLATION),
        ExtractionError::OtherInstallation { .. } => Report::Error(FOLDER_OTHER_INSTALLER),
        ExtractionError::Io { .. } => Report::Error(IO_FAILED),
        ExtractionError::WrongSlot { .. } => Report::Error(SOURCE_WRONG_SLOT),
        ExtractionError::Refused { refusal } => Report::Error(dump_refusal(*refusal)),
        ExtractionError::Media(error) => media(error),
        ExtractionError::Extract(error) => extract(error),
        ExtractionError::Files(error) => Report::Error(files(error)),
    }
}

/// The code a check of an expansion's tree that could not be made reports. A cancel has none. A
/// link on the way to the tree, its root included, or at a manifest's place as it was read, is
/// `folder.links`, as the check's own look finds it. A manifest the tree must hold that is not
/// there, is too large to be one or is not of its extractor's format, and a tree of more entries
/// or longer names than any extraction writes, are `expansion.damaged`. The system's refusal to
/// list a folder of the tree or to read a file of it is `io.failed` whatever it answered, since a
/// check writes nothing.
pub fn verify(error: &VerifyError) -> Report {
    match error {
        VerifyError::Cancelled => Report::Cancelled,
        VerifyError::Links { .. } => Report::Error(FOLDER_LINKS),
        VerifyError::Manifest { .. } | VerifyError::TooLarge { .. } => {
            Report::Error(EXPANSION_DAMAGED)
        }
        VerifyError::Io { .. } => Report::Error(IO_FAILED),
    }
}

/// The code of the problem an expansion's state shows, or `None` when the state is no problem: an
/// expansion absent, on or off, or one whose change is under way or left for a recovery. A tree or
/// a receipt that does not hold is `expansion.damaged`, a tree of an earlier layout than the
/// installed release's launcher writes `expansion.layoutOutdated`, a tree that is on behind another
/// copy the game would use `expansion.shadowed`, a tree the launcher did not write or what it does
/// not write at one of its names `expansion.foreign`, and both trees `expansion.toggleConflict`. A
/// later launcher's state, and a launcher older than the installation, are `state.newerLauncher`,
/// and a folder that holds no installation of the launcher's `expansion.baseMissing`.
pub fn expansion_state(state: ExpansionState) -> Option<&'static str> {
    match state {
        ExpansionState::Absent
        | ExpansionState::Installing
        | ExpansionState::On
        | ExpansionState::Off => None,
        ExpansionState::Damaged => Some(EXPANSION_DAMAGED),
        ExpansionState::Outdated => Some(EXPANSION_LAYOUT_OUTDATED),
        ExpansionState::Shadowed => Some(EXPANSION_SHADOWED),
        ExpansionState::Foreign => Some(EXPANSION_FOREIGN),
        ExpansionState::Conflict => Some(EXPANSION_TOGGLE_CONFLICT),
        ExpansionState::Newer => Some(STATE_NEWER_LAUNCHER),
        ExpansionState::Unavailable => Some(EXPANSION_BASE_MISSING),
    }
}

/// What a change to an expansion, or its plan, fails with reports. A cancel has none. The lock's
/// refusal reports what [`lock`] gives it, and a look at whether the game runs what [`game_use`]
/// gives it, `lock.busy` and `game.running` among them, which are holds: the change can wait for
/// either. The recovery the change makes first reports what [`recover`] gives it, and the
/// expansion's own interrupted change left as it stood what [`expansion_refusal`] gives its
/// refusal. A folder that holds no installation the launcher made is `expansion.baseMissing`; a
/// later launcher's state or receipt, or a tree of a later layout, `state.newerLauncher`; a
/// launcher file older than the installation `launcher.older`; an installation's path the game
/// does not reach files below `path.tooLong`; and a link the change meets on the way of what it
/// looks at, moves or writes `folder.links`. A name the launcher owns already standing where an
/// install makes it, or a receipt where an adoption writes one, is `folder.collision`; nothing the
/// change acts on, the tree it names or the receipt it rewrites among it, `expansion.absent`;
/// what the launcher does not write, or a tree it wrote no receipt for,
/// `expansion.foreign`; both trees `expansion.toggleConflict`; a receipt that cannot be read, and a
/// tree that does not match its manifests, `expansion.damaged`; what the player keeps inside what
/// the change would move, or settings that do not tell where the saves lie,
/// `expansion.playerFilesInside`; and an expansion's folder on another volume or mount than the
/// launcher's state `io.failed`. A reader's failure reports what [`media`] gives it, a dump for
/// another console is `source.wrongSlot`, one refused for its container or content what
/// [`dump_refusal`] gives the refusal, a disc whose sheet lists more tracks than a disc holds
/// `source.damaged`, as a GDI that counts more is, the dump's check or extraction what [`extract`]
/// gives it, and a check of a tree what [`verify`] gives it. A volume found too small for the new
/// tree, before it is written, is `expansion.spaceForRepair` where removing the old tree would make
/// the room, else `space.insufficient`. A move that Windows refused for another program's hold or
/// the folder's permissions is `expansion.inUse`; a move that found its place taken while the
/// change ran, which the change then takes back from, and moves that can be neither finished nor
/// taken back, `recover.failed`. A file operation reports what [`files`] gives it, and the system's
/// refusal to look at, list or change a path what it answered: `space.ranOut` when the disk was
/// full or the quota spent, else `io.failed`.
pub fn expansion(error: &ExpansionError) -> Report {
    match error {
        ExpansionError::Cancelled => Report::Cancelled,
        ExpansionError::Lock(error) => Report::Error(lock(error)),
        ExpansionError::Game(error) => Report::Error(game_use(error)),
        ExpansionError::Recover(error) => recover(error),
        ExpansionError::Left { refusal, .. } => Report::Error(expansion_refusal(*refusal)),
        ExpansionError::Base { .. } => Report::Error(EXPANSION_BASE_MISSING),
        ExpansionError::NewerLauncher | ExpansionError::NewerReceipt => {
            Report::Error(STATE_NEWER_LAUNCHER)
        }
        ExpansionError::OlderLauncher { .. } => Report::Error(LAUNCHER_OLDER),
        ExpansionError::TooLong { .. } => Report::Error(PATH_TOO_LONG),
        ExpansionError::Links { .. } => Report::Error(FOLDER_LINKS),
        ExpansionError::Present { .. } => Report::Error(FOLDER_COLLISION),
        ExpansionError::Absent { .. } => Report::Error(EXPANSION_ABSENT),
        ExpansionError::Foreign { .. } => Report::Error(EXPANSION_FOREIGN),
        ExpansionError::Conflict => Report::Error(EXPANSION_TOGGLE_CONFLICT),
        ExpansionError::ReceiptUnreadable { .. } | ExpansionError::Damaged { .. } => {
            Report::Error(EXPANSION_DAMAGED)
        }
        ExpansionError::PlayerFilesInside { .. } => Report::Error(EXPANSION_PLAYER_FILES_INSIDE),
        ExpansionError::OtherVolume { .. } => Report::Error(IO_FAILED),
        ExpansionError::Dump(error) => media(error),
        ExpansionError::WrongSlot { .. } => Report::Error(SOURCE_WRONG_SLOT),
        ExpansionError::Refused { refusal } => Report::Error(dump_refusal(*refusal)),
        ExpansionError::TooManyTracks { .. } => Report::Error(SOURCE_DAMAGED),
        ExpansionError::Extract(error) => extract(error),
        ExpansionError::Verify(error) => verify(error),
        ExpansionError::Space { .. } => Report::Error(SPACE_INSUFFICIENT),
        ExpansionError::SpaceForRepair { .. } => Report::Error(EXPANSION_SPACE_FOR_REPAIR),
        ExpansionError::InUse { .. } => Report::Error(EXPANSION_IN_USE),
        ExpansionError::Taken { .. } | ExpansionError::Inconsistent { .. } => {
            Report::Error(RECOVER_FAILED)
        }
        ExpansionError::Files(error) => Report::Error(files(error)),
        ExpansionError::Io { source, .. } => Report::Error(written(source)),
    }
}

/// The code of why an expansion's interrupted change was left as it stood: a journal that cannot
/// be read is `journal.unreadable`, and one that does not match what the folder holds
/// `recover.failed`; a move or a removal that Windows refused because another program holds a file
/// in the expansion's folder, or the folder's permissions refuse it, is `expansion.inUse`, and a
/// link met or any other refusal of the system's `recover.failed`.
pub fn expansion_refusal(refusal: ExpansionRefusal) -> &'static str {
    match refusal {
        ExpansionRefusal::JournalUnreadable => JOURNAL_UNREADABLE,
        ExpansionRefusal::Inconsistent | ExpansionRefusal::Failed => RECOVER_FAILED,
        ExpansionRefusal::InUse => EXPANSION_IN_USE,
    }
}

/// The code of what went wrong in a change to an expansion that stands, or of what the player
/// should know of it: a cleanup that stopped part-way, which the next start finishes, is
/// `io.failed`, and another copy of the expansion's maps that the game would use before the tree
/// the change put in place `expansion.shadowed`.
pub fn expansion_notice(notice: &ExpansionNotice) -> &'static str {
    match notice {
        ExpansionNotice::CleanupLeft { .. } => IO_FAILED,
        ExpansionNotice::Shadowed(_) => EXPANSION_SHADOWED,
    }
}

/// The code a failure to read the release feed, check a release or download one of its files
/// reports. A cancel has none. A host that could not be reached is `net.offline`; GitHub's spent
/// limit on unauthenticated requests `net.rateLimited`, a refusal rather than a hold; a request or
/// redirect that would leave GitHub's release hosts `net.untrustedHost`; and any other failure of a
/// request, an answer that is no success, too many redirects or a releases list the launcher does
/// not read among them, `net.failed`, as is a proxy setting the request cannot go through. A
/// release that lacks what it must carry, lists an asset twice, or whose checksum list is
/// malformed or disagrees with GitHub's digest is `release.incomplete`; a checksum list's signature
/// the launcher does not accept `release.signatureInvalid`; and a download that ran past its
/// published size, ended short of it or has another digest `download.corrupt`. A downloaded file
/// that could not be written or read reports what the system answered, as the launcher's own
/// writes do: `space.ranOut` when the disk was full or the quota spent, else `io.failed`.
pub fn release(error: &ReleaseError) -> Report {
    match error {
        ReleaseError::Cancelled => Report::Cancelled,
        ReleaseError::Offline { .. } => Report::Error(NET_OFFLINE),
        ReleaseError::Failed { .. }
        | ReleaseError::Status { .. }
        | ReleaseError::Redirects { .. }
        | ReleaseError::ResponseTooLarge
        | ReleaseError::InvalidResponse { .. }
        | ReleaseError::AssetList { .. }
        | ReleaseError::TooManyReleases
        | ReleaseError::Proxy { .. } => Report::Error(NET_FAILED),
        ReleaseError::RateLimited { .. } => Report::Error(NET_RATE_LIMITED),
        ReleaseError::UntrustedHost { .. } => Report::Error(NET_UNTRUSTED_HOST),
        ReleaseError::Incomplete { .. }
        | ReleaseError::Ambiguous { .. }
        | ReleaseError::ChecksumList { .. }
        | ReleaseError::ChecksumMismatch { .. } => Report::Error(RELEASE_INCOMPLETE),
        ReleaseError::Signature { .. } => Report::Error(RELEASE_SIGNATURE_INVALID),
        ReleaseError::Oversize { .. } | ReleaseError::Corrupt { .. } => {
            Report::Error(DOWNLOAD_CORRUPT)
        }
        ReleaseError::Io { source, .. } => Report::Error(written(source)),
    }
}

/// What an update's failure reports, whether planning or the job met it. A cancel has none. The
/// lock's refusal reports what [`lock`] gives it, the recovery the update makes first what
/// [`recover`] gives it, and the installation's receipt what [`receipt`] gives it. A later
/// launcher's state is `state.newerLauncher`, a launcher file older than the installation
/// `launcher.older`, and a previous update whose cleanup still cannot finish
/// `update.cleanupPending`. The launcher file's sections report what [`sections`] gives them, and
/// a release's files what [`release`] gives them; a refused runtime reports what [`payload`] gives
/// it, but for a staged copy of one of its files that could not be written, which reports what
/// the system answered the write. A downloaded launcher file that carries another release than its
/// own, and a Linux archive that holds anything but the launcher program alone, are
/// `release.incomplete`: they matched the release's digests, so the release itself is at fault. A
/// release record that names a file no runtime holds is `install.receiptInvalid`, a new name that
/// differs from an installed one in letter case alone `update.caseChange`, something the launcher
/// did not put where a new name goes `update.unownedFile`, a link on the installation's path or on
/// the way of what the update moves `folder.links`, an installed file or the launcher copy changed
/// `update.ownedFileChanged`, and a volume found too small for what the update downloads or
/// stages, before it does, `space.insufficient`. A look at whether the game runs reports what
/// [`game_use`] gives it, `game.running` among it, a hold; a staged game that does not answer
/// where the installed one does is `game.probeFailed`; and the disc's icon reports as an
/// install's does. A runtime that changes more names than the update's journal can list is
/// `payload.damaged`. Something put in a place the update was moving a file into, and moves that
/// can be neither finished nor taken back, are `recover.failed`. A file operation reports what
/// [`files`] gives it, and the update's own writes what the system answered: `space.ranOut` when
/// the disk was full or the quota spent, else `io.failed`.
pub fn update(error: &UpdateError) -> Report {
    match error {
        UpdateError::Cancelled => Report::Cancelled,
        UpdateError::Lock(error) => Report::Error(lock(error)),
        UpdateError::Recover(error) => recover(error),
        UpdateError::Receipt(error) => Report::Error(receipt(error)),
        UpdateError::NewerLauncher => Report::Error(STATE_NEWER_LAUNCHER),
        UpdateError::OlderLauncher { .. } => Report::Error(LAUNCHER_OLDER),
        UpdateError::CleanupPending => Report::Error(UPDATE_CLEANUP_PENDING),
        UpdateError::Source(error) => sections(error),
        UpdateError::Runtime(PayloadError::Io(source)) => Report::Error(written(source)),
        UpdateError::Runtime(error) => payload(error),
        UpdateError::Release(error) => release(error),
        UpdateError::SourceMismatch { .. } | UpdateError::Archive { .. } => {
            Report::Error(RELEASE_INCOMPLETE)
        }
        UpdateError::InstalledNames { .. } => Report::Error(INSTALL_RECEIPT_INVALID),
        UpdateError::CaseChange { .. } => Report::Error(UPDATE_CASE_CHANGE),
        UpdateError::Unowned { .. } => Report::Error(UPDATE_UNOWNED_FILE),
        UpdateError::Links { .. } => Report::Error(FOLDER_LINKS),
        UpdateError::OwnedFileChanged { .. } => Report::Error(UPDATE_OWNED_FILE_CHANGED),
        UpdateError::Space { .. } => Report::Error(SPACE_INSUFFICIENT),
        UpdateError::Game(error) => Report::Error(game_use(error)),
        UpdateError::ProbeRefused { .. } => Report::Error(GAME_PROBE_FAILED),
        UpdateError::Icon(error) => icon(error),
        UpdateError::JournalTooLarge { .. } => Report::Error(PAYLOAD_DAMAGED),
        UpdateError::Changed { .. } | UpdateError::Inconsistent { .. } => {
            Report::Error(RECOVER_FAILED)
        }
        UpdateError::Files(error) => Report::Error(files(error)),
        UpdateError::Io { source, .. } => Report::Error(written(source)),
    }
}

/// The code of what a job waits for to end, which the page shows while the job holds: the game
/// running from the installation is `game.running`, and another job holding the installation's
/// lock `lock.busy`, as the refusals the holds are made from report them.
pub fn hold(hold: Hold) -> &'static str {
    match hold {
        Hold::GameRunning => GAME_RUNNING,
        Hold::LockBusy => LOCK_BUSY,
    }
}

/// The code of a rule of the N64 ROM's format: a ROM shorter than its header, or cut off within a
/// word, is `source.incomplete`, and a file whose first word is that of no byte order a cartridge
/// is kept in is no ROM the launcher knows, `source.unrecognized`. Every other rule is
/// `source.damaged`.
fn rom_rule(rule: RomRule) -> &'static str {
    match rule {
        RomRule::Header => SOURCE_INCOMPLETE,
        RomRule::ByteOrder => SOURCE_UNRECOGNIZED,
        RomRule::RomTooLarge
        | RomRule::RomdiskHeader
        | RomRule::OutsideData
        | RomRule::DirectoryCount
        | RomRule::DirectoryOverlap
        | RomRule::RecordPlace
        | RomRule::UnterminatedPath
        | RomRule::NonAsciiPath
        | RomRule::LeadingSlash
        | RomRule::UnsafePath
        | RomRule::DuplicatePath
        | RomRule::Collision
        | RomRule::Flags
        | RomRule::FileSize
        | RomRule::FileOverlap
        | RomRule::ExpandedSize
        | RomRule::Deflate
        | RomRule::DeflateEnd
        | RomRule::DeflateTrailer
        | RomRule::OverlayPadding
        | RomRule::OverlayMetadata
        | RomRule::OverlayName
        | RomRule::WadHeader
        | RomRule::WadDirectory
        | RomRule::WadSection => SOURCE_DAMAGED,
    }
}

/// The code of a rule of the Dreamcast disc's format, of the sheet that lists its track files, or
/// of the raw sectors they keep: a rule that tells of a part of the disc that is not there is
/// `source.incomplete`, one that tells of a container the launcher does not read
/// `source.unsupportedContainer`, the boot area of another game `source.otherGame`, and a file too
/// long to be a sheet `source.unrecognized`. Every other rule is `source.damaged`.
fn disc_rule(rule: DiscRule) -> &'static str {
    match rule {
        DiscRule::MissingTrack
        | DiscRule::TruncatedTrack
        | DiscRule::ShortRead
        | DiscRule::NoSheet => SOURCE_INCOMPLETE,
        DiscRule::TrackPerFile
        | DiscRule::TrackMode
        | DiscRule::GdiSectorSize
        | DiscRule::GdiOffset
        | DiscRule::HighDensityStart
        | DiscRule::SeveralSheets => SOURCE_UNSUPPORTED_CONTAINER,
        DiscRule::NotGauntletLegends => SOURCE_OTHER_GAME,
        DiscRule::SheetTooLarge => SOURCE_UNRECOGNIZED,
        DiscRule::SectorHeader
        | DiscRule::SectorBcd
        | DiscRule::SectorTime
        | DiscRule::SheetText
        | DiscRule::TrackName
        | DiscRule::MissingIndex
        | DiscRule::NumberTooLarge
        | DiscRule::CueTime
        | DiscRule::CueLine
        | DiscRule::IncompleteSheet
        | DiscRule::DuplicateTrack
        | DiscRule::GdiCount
        | DiscRule::GdiLine
        | DiscRule::GdiTrackNumber
        | DiscRule::GdiTrackType
        | DiscRule::GdiFirstSector
        | DiscRule::OverlappingTracks
        | DiscRule::ExtentOutside
        | DiscRule::SectorAddress
        | DiscRule::SectorEdc
        | DiscRule::TextField
        | DiscRule::VolumeDescriptor
        | DiscRule::RootNotDirectory
        | DiscRule::BothEndian
        | DiscRule::RecordTruncated
        | DiscRule::RecordUnsupported
        | DiscRule::FileIdentifier
        | DiscRule::DirectoryShape
        | DiscRule::Entries
        | DiscRule::EntryName
        | DiscRule::SizesHeader
        | DiscRule::SizesTable
        | DiscRule::SizesName
        | DiscRule::SizesNoName
        | DiscRule::SizesNameUnsafe
        | DiscRule::SizesDuplicate
        | DiscRule::SizesExtent
        | DiscRule::SizesConflict => SOURCE_DAMAGED,
    }
}

/// The code of a rule of a GameCube disc image's format, of the CISO it may come in, of its
/// disc's header or of its file table: an image that ends before what it must hold, a file of the
/// disc's tree included, is `source.incomplete`; a block size no GameCube CISO keeps, as a PSP's
/// CSO gives, and an NKit image, are containers the launcher does not read,
/// `source.unsupportedContainer`; a header without a GameCube disc's mark is no dump the launcher
/// knows, `source.unrecognized`; another game's disc is `source.otherGame`; and the game's disc of
/// another region, another of its discs or a later revision is `source.otherRevision`. A CISO's
/// broken map, and a file table broken, unsafe, too large or without what the game needs, are
/// `source.damaged`.
fn gamecube_rule(rule: GameCubeRule) -> &'static str {
    match rule {
        GameCubeRule::CisoHeader
        | GameCubeRule::CisoData
        | GameCubeRule::OutsideImage
        | GameCubeRule::TruncatedIso
        | GameCubeRule::TruncatedFile => SOURCE_INCOMPLETE,
        GameCubeRule::CisoBlockSize | GameCubeRule::Nkit => SOURCE_UNSUPPORTED_CONTAINER,
        GameCubeRule::NotGameCube => SOURCE_UNRECOGNIZED,
        GameCubeRule::OtherGame => SOURCE_OTHER_GAME,
        GameCubeRule::OtherRegion | GameCubeRule::DiscNumber | GameCubeRule::Revision => {
            SOURCE_OTHER_REVISION
        }
        GameCubeRule::CisoMap
        | GameCubeRule::FstExtent
        | GameCubeRule::FstRoot
        | GameCubeRule::FstEntry
        | GameCubeRule::UnsafeName
        | GameCubeRule::DuplicatePath
        | GameCubeRule::PathTooLong
        | GameCubeRule::Nesting
        | GameCubeRule::RootNotFolder
        | GameCubeRule::TooManyEntries
        | GameCubeRule::TotalSize
        | GameCubeRule::MissingRoots
        | GameCubeRule::MissingData => SOURCE_DAMAGED,
    }
}

/// The code of a rule of a disc icon's TPL: `source.damaged`, whichever rule it breaks, since the
/// icon comes from a disc whose header and file table the reader took, and the US disc's icon
/// breaks none.
fn tpl_rule(rule: TplRule) -> &'static str {
    match rule {
        TplRule::Size
        | TplRule::Directory
        | TplRule::Header
        | TplRule::Dimensions
        | TplRule::Format
        | TplRule::Pixels => SOURCE_DAMAGED,
    }
}

/// What a failure to set the disc's icon into the game's executable reports, for an install and an
/// update alike: an icon that is no TPL the launcher decodes reports what [`media`] gives it, a
/// frame that is no icon's is `source.damaged`, and the system's refusal to set the icon in, which
/// rewrites the executable, or to read it back and write it through to its disk, reports what the
/// system answered, as the launcher's own writes do.
fn icon(error: &IconError) -> Report {
    match error {
        IconError::Tpl(error) => media(error),
        IconError::Decoded => Report::Error(SOURCE_DAMAGED),
        IconError::Embed { source, .. } | IconError::Rehash { source, .. } => {
            Report::Error(written(source))
        }
    }
}

/// The code a failed write reports, by what the system answered: `space.ranOut` when the disk was
/// full or the quota spent, else `io.failed`.
fn written(error: &io::Error) -> &'static str {
    // The system's kinds of failure are an open set, so this match alone ends in a wildcard: every
    // kind but the two that mean no room is left is a write that failed.
    match error.kind() {
        io::ErrorKind::StorageFull | io::ErrorKind::QuotaExceeded => SPACE_RAN_OUT,
        _ => IO_FAILED,
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use std::collections::BTreeSet;
    use std::fs::File;
    use std::io;
    use std::path::{Path, PathBuf};
    use std::time::Duration;

    use gdl_extract::{
        Expansion, ExtractError, FingerprintRule, NativeRule, TreeRule, VerifyError, verify_tree,
    };
    use gdl_files::{
        ALPHA_NAMES, Cancel, DISC_NAMES, FilesError, Hold, Job, MAX_INSTALL_ROOT_UTF16,
        MAX_JSON_LEN, NoProgress, PAYLOAD_NAMES, RelPath,
    };
    use gdl_fixtures::{
        GAMECUBE_FIXTURE_FINGERPRINTS, InstallFixture, RuntimeFiles, append_sections,
        expansion_rom, icon_iso, link_folder, make_alpha_markers, pretty_json, sign_with_test_key,
        synthetic_ciso, synthetic_iso, test_public_key, tiny_elf, tiny_pe, tpl,
    };
    #[cfg(windows)]
    use gdl_fixtures::{fake_sign, long_root};
    use gdl_install::catalog::{CopyPlace, UsedCopy};
    use gdl_install::expansions::{
        self, EXPANSION_RECEIPT, EXTRACTED, EXTRACTED_OFF, ExpansionError, ExpansionFailure,
        ExpansionNotice, ExpansionRefusal, ExpansionState, PlayerFiles,
    };
    use gdl_install::{
        Blocker, BuildInfo, Changes, DestinationError, DiscTrust, ExpansionRecovery, FolderError,
        FolderState, GameStartError, GameUseError, INSTALL_JOURNAL, INSTALL_STAGING_PREFIX,
        IconError, InstallError, InstallFailure, InstallFolder, InstallNotice, JOURNAL_DIR,
        JOURNAL_NAMES, JOURNAL_SCHEMA, KnownFolder, LockError, MIN_LAUNCHER, PayloadError,
        RECEIPT_FILE, RUNTIME_SECTION, ReceiptError, RecoverError, RecoveryError, STATE_DIR,
        Sections, SectionsError, UPDATE_JOURNAL, UPDATE_STAGING_PREFIX, Unrecorded, Unsupported,
        UpdateError, UpdateFailure, UpdateNotice, UpdateRequest, UpdateSource, Warning,
        install_game, judge_destination, plan_install, recover_install,
    };
    use gdl_media::{
        Console, DiscRule, DumpRefusal, GameCubeImage, GameCubeRule, MediaError, RomRule, TplRule,
        Verdict, first_frame, identify,
    };
    use gdl_release::{
        ChecksumList, Keyring, Platform, ProxySettings, ReleaseError, Version, checksums_asset,
        launcher_asset,
    };
    use serde_json::json;

    use super::{ActionContext, actions, game_exit, launch, session, start_refusal};
    use crate::error::{Action, ChangesView, LauncherError, SessionError};
    use crate::game::GameExit;
    use crate::window_start::{StartRefusal, WebviewVersion};
    use gdl_install::{LaunchError, LaunchSettingsError};

    use super::{
        CODES, Report, blocker, chosen_file, destination, dump_refusal, expansion,
        expansion_notice, expansion_refusal, expansion_state, extract, extraction, files, folder,
        game_start, game_use, hold, install, launch_settings, lock, media, notice, payload,
        receipt, recover, recovery, refusal, release, sections, state, update, update_notice,
        verify, warning,
    };
    use crate::extraction::{ExtractionError, output_name};
    use crate::privilege::Refusal;

    /// What a broken rule of a runtime, or of the launcher file that carries it, reports.
    const DAMAGED: Report = Report::Error("payload.damaged");

    /// What a failure to read or copy a runtime, or to read the launcher file, reports.
    const FAILED: Report = Report::Error("io.failed");

    /// The version of the launcher that installs and recovers in the tests, and of its runtime.
    const VERSION: &str = "1.0.0-beta";

    /// The version of the release, and of the launcher that carries it, that the tests update an
    /// installation of [`VERSION`] to.
    const NEXT: &str = "1.0.0-beta.1";

    /// Every rule of the N64 ROM's format, with its code: only a ROM cut short and a file of no
    /// byte order are told apart from damage.
    const ROM_RULES: [(RomRule, &str); 27] = [
        (RomRule::Header, "source.incomplete"),
        (RomRule::ByteOrder, "source.unrecognized"),
        (RomRule::RomTooLarge, "source.damaged"),
        (RomRule::RomdiskHeader, "source.damaged"),
        (RomRule::OutsideData, "source.damaged"),
        (RomRule::DirectoryCount, "source.damaged"),
        (RomRule::DirectoryOverlap, "source.damaged"),
        (RomRule::RecordPlace, "source.damaged"),
        (RomRule::UnterminatedPath, "source.damaged"),
        (RomRule::NonAsciiPath, "source.damaged"),
        (RomRule::LeadingSlash, "source.damaged"),
        (RomRule::UnsafePath, "source.damaged"),
        (RomRule::DuplicatePath, "source.damaged"),
        (RomRule::Collision, "source.damaged"),
        (RomRule::Flags, "source.damaged"),
        (RomRule::FileSize, "source.damaged"),
        (RomRule::FileOverlap, "source.damaged"),
        (RomRule::ExpandedSize, "source.damaged"),
        (RomRule::Deflate, "source.damaged"),
        (RomRule::DeflateEnd, "source.damaged"),
        (RomRule::DeflateTrailer, "source.damaged"),
        (RomRule::OverlayPadding, "source.damaged"),
        (RomRule::OverlayMetadata, "source.damaged"),
        (RomRule::OverlayName, "source.damaged"),
        (RomRule::WadHeader, "source.damaged"),
        (RomRule::WadDirectory, "source.damaged"),
        (RomRule::WadSection, "source.damaged"),
    ];

    /// Every rule of the Dreamcast disc's format, its sheet's and its sectors', with its code.
    const DISC_RULES: [(DiscRule, &str); 50] = [
        (DiscRule::SectorHeader, "source.damaged"),
        (DiscRule::SectorBcd, "source.damaged"),
        (DiscRule::SectorTime, "source.damaged"),
        (DiscRule::SheetText, "source.damaged"),
        (DiscRule::SheetTooLarge, "source.unrecognized"),
        (DiscRule::TrackName, "source.damaged"),
        (DiscRule::MissingIndex, "source.damaged"),
        (DiscRule::TrackPerFile, "source.unsupportedContainer"),
        (DiscRule::NumberTooLarge, "source.damaged"),
        (DiscRule::TrackMode, "source.unsupportedContainer"),
        (DiscRule::CueTime, "source.damaged"),
        (DiscRule::CueLine, "source.damaged"),
        (DiscRule::IncompleteSheet, "source.damaged"),
        (DiscRule::DuplicateTrack, "source.damaged"),
        (DiscRule::GdiCount, "source.damaged"),
        (DiscRule::GdiLine, "source.damaged"),
        (DiscRule::GdiTrackNumber, "source.damaged"),
        (DiscRule::GdiTrackType, "source.damaged"),
        (DiscRule::GdiSectorSize, "source.unsupportedContainer"),
        (DiscRule::GdiOffset, "source.unsupportedContainer"),
        (DiscRule::MissingTrack, "source.incomplete"),
        (DiscRule::TruncatedTrack, "source.incomplete"),
        (DiscRule::GdiFirstSector, "source.damaged"),
        (DiscRule::OverlappingTracks, "source.damaged"),
        (DiscRule::HighDensityStart, "source.unsupportedContainer"),
        (DiscRule::ExtentOutside, "source.damaged"),
        (DiscRule::ShortRead, "source.incomplete"),
        (DiscRule::SectorAddress, "source.damaged"),
        (DiscRule::SectorEdc, "source.damaged"),
        (DiscRule::NotGauntletLegends, "source.otherGame"),
        (DiscRule::TextField, "source.damaged"),
        (DiscRule::VolumeDescriptor, "source.damaged"),
        (DiscRule::RootNotDirectory, "source.damaged"),
        (DiscRule::BothEndian, "source.damaged"),
        (DiscRule::RecordTruncated, "source.damaged"),
        (DiscRule::RecordUnsupported, "source.damaged"),
        (DiscRule::FileIdentifier, "source.damaged"),
        (DiscRule::DirectoryShape, "source.damaged"),
        (DiscRule::Entries, "source.damaged"),
        (DiscRule::EntryName, "source.damaged"),
        (DiscRule::SizesHeader, "source.damaged"),
        (DiscRule::SizesTable, "source.damaged"),
        (DiscRule::SizesName, "source.damaged"),
        (DiscRule::SizesNoName, "source.damaged"),
        (DiscRule::SizesNameUnsafe, "source.damaged"),
        (DiscRule::SizesDuplicate, "source.damaged"),
        (DiscRule::SizesExtent, "source.damaged"),
        (DiscRule::SizesConflict, "source.damaged"),
        (DiscRule::NoSheet, "source.incomplete"),
        (DiscRule::SeveralSheets, "source.unsupportedContainer"),
    ];

    /// Every rule of a GameCube image's format, its CISO's, its disc's header's and its file
    /// table's, with its code.
    const GAMECUBE_RULES: [(GameCubeRule, &str); 25] = [
        (GameCubeRule::CisoHeader, "source.incomplete"),
        (GameCubeRule::CisoBlockSize, "source.unsupportedContainer"),
        (GameCubeRule::CisoMap, "source.damaged"),
        (GameCubeRule::CisoData, "source.incomplete"),
        (GameCubeRule::OutsideImage, "source.incomplete"),
        (GameCubeRule::TruncatedIso, "source.incomplete"),
        (GameCubeRule::NotGameCube, "source.unrecognized"),
        (GameCubeRule::OtherGame, "source.otherGame"),
        (GameCubeRule::OtherRegion, "source.otherRevision"),
        (GameCubeRule::DiscNumber, "source.otherRevision"),
        (GameCubeRule::Revision, "source.otherRevision"),
        (GameCubeRule::Nkit, "source.unsupportedContainer"),
        (GameCubeRule::FstExtent, "source.damaged"),
        (GameCubeRule::FstRoot, "source.damaged"),
        (GameCubeRule::FstEntry, "source.damaged"),
        (GameCubeRule::UnsafeName, "source.damaged"),
        (GameCubeRule::DuplicatePath, "source.damaged"),
        (GameCubeRule::PathTooLong, "source.damaged"),
        (GameCubeRule::Nesting, "source.damaged"),
        (GameCubeRule::TruncatedFile, "source.incomplete"),
        (GameCubeRule::RootNotFolder, "source.damaged"),
        (GameCubeRule::TooManyEntries, "source.damaged"),
        (GameCubeRule::TotalSize, "source.damaged"),
        (GameCubeRule::MissingRoots, "source.damaged"),
        (GameCubeRule::MissingData, "source.damaged"),
    ];

    /// Every rule a disc's files may break against the fingerprints it is held to.
    const FINGERPRINT_RULES: [FingerprintRule; 3] = [
        FingerprintRule::Missing,
        FingerprintRule::Unexpected,
        FingerprintRule::Digest,
    ];

    /// Every rule of a disc icon's TPL, with its code.
    const TPL_RULES: [(TplRule, &str); 6] = [
        (TplRule::Size, "source.damaged"),
        (TplRule::Directory, "source.damaged"),
        (TplRule::Header, "source.damaged"),
        (TplRule::Dimensions, "source.damaged"),
        (TplRule::Format, "source.damaged"),
        (TplRule::Pixels, "source.damaged"),
    ];

    /// Every reason a dump is refused for its container or its identity, with its code.
    const DUMP_REFUSALS: [(DumpRefusal, &str); 7] = [
        (DumpRefusal::OtherGame, "source.otherGame"),
        (DumpRefusal::OtherRevision, "source.otherRevision"),
        (DumpRefusal::HashMismatch, "dump.hashMismatch"),
        (
            DumpRefusal::UnsupportedContainer,
            "source.unsupportedContainer",
        ),
        (DumpRefusal::Cdi, "dump.dc.cdi"),
        (DumpRefusal::Archive, "source.archive"),
        (DumpRefusal::Unrecognized, "source.unrecognized"),
    ];

    /// Every state a folder can be in, with the code of the problem it shows.
    const STATES: [(FolderState, Option<&str>); 14] = [
        (FolderState::Absent, None),
        (FolderState::NotDirectory, Some("folder.notDirectory")),
        (FolderState::Links, Some("folder.links")),
        (FolderState::Unreadable, Some("io.failed")),
        (FolderState::JournalUnreadable, Some("journal.unreadable")),
        (FolderState::OtherInstaller, Some("folder.otherInstaller")),
        (FolderState::Empty, None),
        (FolderState::NotInstalled, None),
        (FolderState::Pending, None),
        (FolderState::Installed, None),
        (FolderState::ReceiptInvalid, Some("install.receiptInvalid")),
        (FolderState::OtherPlatform, Some("install.otherPlatform")),
        (FolderState::GameMissing, Some("game.missing")),
        (FolderState::NewerLauncher, Some("state.newerLauncher")),
    ];

    /// Every token or user the window refuses to start under, with its code.
    const REFUSALS: [(Refusal, &str); 2] = [
        (Refusal::Elevated, "elevated.refused"),
        (Refusal::Root, "root.refused"),
    ];

    /// Every condition a job holds for, with its code.
    const HOLDS: [(Hold, &str); 2] = [
        (Hold::GameRunning, "game.running"),
        (Hold::LockBusy, "lock.busy"),
    ];

    /// Every state an expansion can be in, in the order of [`ExpansionState::ALL`], with the code
    /// of the problem it shows.
    const EXPANSION_STATES: [(ExpansionState, Option<&str>); 11] = [
        (ExpansionState::Absent, None),
        (ExpansionState::Installing, None),
        (ExpansionState::On, None),
        (ExpansionState::Off, None),
        (ExpansionState::Damaged, Some("expansion.damaged")),
        (ExpansionState::Outdated, Some("expansion.layoutOutdated")),
        (ExpansionState::Shadowed, Some("expansion.shadowed")),
        (ExpansionState::Foreign, Some("expansion.foreign")),
        (ExpansionState::Conflict, Some("expansion.toggleConflict")),
        (ExpansionState::Newer, Some("state.newerLauncher")),
        (ExpansionState::Unavailable, Some("expansion.baseMissing")),
    ];

    /// Every reason an expansion's interrupted change is left as it stood, in the order of
    /// [`ExpansionRefusal::ALL`], with its code.
    const EXPANSION_REFUSALS: [(ExpansionRefusal, &str); 4] = [
        (ExpansionRefusal::JournalUnreadable, "journal.unreadable"),
        (ExpansionRefusal::Inconsistent, "recover.failed"),
        (ExpansionRefusal::InUse, "expansion.inUse"),
        (ExpansionRefusal::Failed, "recover.failed"),
    ];

    /// The machine a program's header names for ARM64, a system that runs x64 programs only by
    /// emulating them.
    const ARM64_MACHINE: u16 = 0xAA64;

    /// A Windows build before 1903: 1809's.
    const OLD_WINDOWS_BUILD: u32 = 17_763;

    /// When a spent limit on the feed's requests ends, in seconds since the Unix epoch.
    const RATE_LIMIT_RESET: u64 = 1_764_003_600;

    /// Room no volume has.
    const MORE_THAN_ANY_VOLUME: u64 = u64::MAX;

    /// Every known folder a destination may lie in.
    const KNOWN_FOLDERS: [KnownFolder; 5] = [
        KnownFolder::Documents,
        KnownFolder::Desktop,
        KnownFolder::Pictures,
        KnownFolder::Videos,
        KnownFolder::Music,
    ];

    /// A path that a refusal names.
    fn path() -> PathBuf {
        PathBuf::from("Gauntlet Dark Legacy")
    }

    /// A name that a refusal names.
    fn name() -> Box<str> {
        "data/config.json".into()
    }

    /// What a refusal says is wrong.
    fn detail() -> Box<str> {
        "what was found".into()
    }

    /// A release's asset that a failure of the feed or of a download names.
    fn asset() -> Box<str> {
        "GauntletDarkLegacy-1.0.0-beta-windows-x64-launcher.exe".into()
    }

    /// A request to the release feed that a failure names.
    fn feed_url() -> Box<str> {
        "https://api.github.com/repos/sabishii-bit/Gauntlet-Dark-Legacy-PC-Port/releases?page=1"
            .into()
    }

    /// The system's refusal to let a path be looked at or read.
    fn denied() -> io::Error {
        io::Error::from(io::ErrorKind::PermissionDenied)
    }

    /// The refusal a runtime's release record gets for an inventory that names a file outside the
    /// runtime, as the record's reader gives it.
    fn name_refusal() -> PayloadError {
        let record =
            br#"{"version": "1.0.0-beta", "commit": "test-commit", "platform": "linux-x64",
            "executable": "gauntlet", "files": {"../escaped": ""}}"#;
        let error = BuildInfo::parse(record).expect_err("a name outside the runtime is refused");
        assert!(matches!(error, PayloadError::Name { .. }), "{error}");
        error
    }

    /// One refusal of every kind a runtime zip gets, with what each reports. A refusal of the
    /// launcher file's sections comes once for each report the sections give.
    fn payload_refusals() -> Vec<(PayloadError, Report)> {
        vec![
            (PayloadError::Archive, DAMAGED),
            (PayloadError::Zip64, DAMAGED),
            (PayloadError::Rows { detail: detail() }, DAMAGED),
            (PayloadError::TooManyEntries { count: 20_001 }, DAMAGED),
            (PayloadError::TooLarge { bytes: 7 }, DAMAGED),
            (PayloadError::Encrypted { name: name() }, DAMAGED),
            (
                PayloadError::Method {
                    name: name(),
                    method: 12,
                },
                DAMAGED,
            ),
            (PayloadError::DataDescriptor { name: name() }, DAMAGED),
            (PayloadError::LocalHeader { detail: detail() }, DAMAGED),
            (name_refusal(), DAMAGED),
            (PayloadError::Directory { name: name() }, DAMAGED),
            (PayloadError::Link { name: name() }, DAMAGED),
            (PayloadError::Duplicate { name: name() }, DAMAGED),
            (PayloadError::Conflict { name: name() }, DAMAGED),
            (PayloadError::UnknownRoot { name: name() }, DAMAGED),
            (PayloadError::FileAsFolder { name: name() }, DAMAGED),
            (PayloadError::FolderAsFile { name: name() }, DAMAGED),
            (PayloadError::PlatformRoot { name: name() }, DAMAGED),
            (PayloadError::DataNotJson { name: name() }, DAMAGED),
            (PayloadError::Missing { name: name() }, DAMAGED),
            (PayloadError::BuildInfoTooLarge { bytes: 7 }, DAMAGED),
            (PayloadError::BuildInfo { detail: detail() }, DAMAGED),
            (
                PayloadError::Version {
                    text: "v1.0".into(),
                },
                DAMAGED,
            ),
            (
                PayloadError::Platform {
                    text: "another-os".into(),
                },
                DAMAGED,
            ),
            (
                PayloadError::Executable {
                    name: "game".into(),
                },
                DAMAGED,
            ),
            (PayloadError::Digest { name: name() }, DAMAGED),
            (PayloadError::Inventory { name: name() }, DAMAGED),
            (PayloadError::VersionFile, DAMAGED),
            (
                PayloadError::Damaged {
                    name: name(),
                    detail: detail(),
                },
                DAMAGED,
            ),
            (
                PayloadError::OtherPlatform {
                    platform: Platform::LinuxX64,
                },
                DAMAGED,
            ),
            (
                PayloadError::OtherVersion {
                    found: "1.0.1".into(),
                    expected: "1.0.0-beta".into(),
                },
                DAMAGED,
            ),
            (PayloadError::Cancelled, Report::Cancelled),
            (
                PayloadError::Sections(SectionsError::Cancelled),
                Report::Cancelled,
            ),
            (PayloadError::Sections(SectionsError::Io(denied())), FAILED),
            (
                PayloadError::Sections(SectionsError::MissingSection {
                    name: "runtime.zip".into(),
                }),
                DAMAGED,
            ),
            (PayloadError::Io(denied()), FAILED),
        ]
    }

    /// One refusal of every kind the launcher file's sections get, with what each reports: a copy
    /// of the file whose writer would not take it once for each of the system's answers.
    fn sections_refusals() -> Vec<(SectionsError, Report)> {
        let section = || -> Box<str> { "runtime.zip".into() };
        let mut refusals: Vec<(SectionsError, Report)> = write_failures()
            .into_iter()
            .map(|(source, code)| (SectionsError::Write(source), Report::Error(code)))
            .collect();
        refusals.extend([
            (SectionsError::Io(denied()), FAILED),
            (SectionsError::UnknownProgram, DAMAGED),
            (
                SectionsError::PeHeaders {
                    detail: "PE headers run past the file",
                },
                DAMAGED,
            ),
            (
                SectionsError::ElfHeaders {
                    detail: "ELF ranges run past the file",
                },
                DAMAGED,
            ),
            (SectionsError::CertificatesUnaligned, DAMAGED),
            (SectionsError::CertificatesNotAtEnd, DAMAGED),
            (SectionsError::CertificatesInsideImage, DAMAGED),
            (SectionsError::TableLength { len: 0 }, DAMAGED),
            (SectionsError::TableHash, DAMAGED),
            (SectionsError::TableJson { detail: detail() }, DAMAGED),
            (SectionsError::Schema { found: 2 }, DAMAGED),
            (
                SectionsError::ProgramLength {
                    recorded: 0x200,
                    actual: 0x400,
                },
                DAMAGED,
            ),
            (SectionsError::SectionName { name: section() }, DAMAGED),
            (
                SectionsError::SectionDigestText { name: section() },
                DAMAGED,
            ),
            (SectionsError::SectionTooLarge { name: section() }, DAMAGED),
            (
                SectionsError::SectionPlace {
                    name: section(),
                    offset: 0x200,
                    size: 0x100,
                    reason: "does not start where the program or the section before it ends",
                },
                DAMAGED,
            ),
            (SectionsError::TableNotAfterSections, DAMAGED),
            (SectionsError::SectionDigest { name: section() }, DAMAGED),
            (SectionsError::MissingSection { name: section() }, DAMAGED),
            (SectionsError::NoSections, DAMAGED),
            (SectionsError::Cancelled, Report::Cancelled),
        ]);
        refusals
    }

    /// One refusal of every kind an installation's receipt gets, with its code.
    fn receipt_refusals() -> Vec<(ReceiptError, &'static str)> {
        vec![
            (ReceiptError::Links { path: path() }, "folder.links"),
            (
                ReceiptError::Unreadable { detail: detail() },
                "install.receiptInvalid",
            ),
            (
                ReceiptError::Disagrees { field: "version" },
                "install.receiptInvalid",
            ),
            (
                ReceiptError::OtherPlatform {
                    platform: Platform::LinuxX64,
                },
                "install.otherPlatform",
            ),
            (
                ReceiptError::GameMissing { executable: path() },
                "game.missing",
            ),
            (
                ReceiptError::Io {
                    path: path(),
                    source: denied(),
                },
                "io.failed",
            ),
        ]
    }

    /// One refusal of every kind a folder gets as an installation's, with its code.
    fn folder_refusals() -> Vec<(FolderError, &'static str)> {
        vec![
            (FolderError::Links { path: path() }, "folder.links"),
            (
                FolderError::NotDirectory { path: path() },
                "folder.notDirectory",
            ),
            (FolderError::Absent { path: path() }, "folder.notDirectory"),
            (
                FolderError::Io {
                    path: path(),
                    source: denied(),
                },
                "io.failed",
            ),
        ]
    }

    /// One refusal of every kind an installation's lock gets, with its code.
    fn lock_refusals() -> Vec<(LockError, &'static str)> {
        vec![
            (LockError::Busy, "lock.busy"),
            (LockError::Links { path: path() }, "folder.links"),
            (LockError::NoStateFolder { path: path() }, "io.failed"),
            (
                LockError::Io {
                    path: path(),
                    source: denied(),
                },
                "io.failed",
            ),
        ]
    }

    /// One refusal of every kind a change to an installation's game gets, with its code.
    fn game_use_refusals() -> Vec<(GameUseError, &'static str)> {
        vec![
            (GameUseError::Running, "game.running"),
            (GameUseError::Missing, "game.missing"),
            (
                GameUseError::NotWritable { path: path() },
                "folder.notWritable",
            ),
            (
                GameUseError::Io {
                    path: path(),
                    source: denied(),
                },
                "io.failed",
            ),
        ]
    }

    /// One failure of every kind the game's version probe meets, with what each reports.
    fn game_start_refusals() -> Vec<(GameStartError, Report)> {
        let failed = Report::Error("game.probeFailed");
        vec![
            (GameStartError::NotAbsolute, failed),
            (GameStartError::Start(denied()), failed),
            (GameStartError::TimedOut, failed),
            (GameStartError::Cancelled, Report::Cancelled),
            (GameStartError::Io(denied()), failed),
        ]
    }

    /// Every way Play can fail, including every refusal nested in its receipt error.
    fn launch_errors() -> Vec<(LaunchError, &'static str)> {
        let mut errors: Vec<_> = receipt_refusals()
            .into_iter()
            .map(|(error, code)| (LaunchError::Receipt(error), code))
            .collect();
        errors.extend([
            (LaunchError::Missing { executable: path() }, "game.missing"),
            (LaunchError::Start(denied()), "game.startFailed"),
        ]);
        errors
    }

    /// Every failure the session itself reports, independent of a worker's underlying job.
    fn session_errors() -> Vec<(SessionError, Report)> {
        let internal = Report::Error("internal");
        let mut errors = vec![
            (SessionError::JobRunning, internal),
            (SessionError::NotChecking, internal),
            (SessionError::Checking, internal),
            (SessionError::JobUnknown { job: "j-1".into() }, internal),
            (SessionError::Panicked { detail: detail() }, internal),
            (SessionError::PlanUnknown { plan: "p-1".into() }, internal),
            (SessionError::NotRecoverable { path: path() }, internal),
            (
                SessionError::PathRefused {
                    given: "relative".into(),
                },
                internal,
            ),
            (SessionError::PathNotGiven { path: path() }, internal),
            (SessionError::NotChangeable { path: path() }, internal),
            (SessionError::NoRuntime, DAMAGED),
            (SessionError::NotOffered, internal),
            (SessionError::NoUpdate, internal),
            (SessionError::NoGameLog { folder: path() }, internal),
            (
                SessionError::LinkUnknown {
                    id: "unknown".into(),
                },
                internal,
            ),
            (
                SessionError::StateUnknown {
                    id: "unknown".into(),
                },
                internal,
            ),
            (SessionError::TextSize { given: 1.1 }, internal),
            (
                SessionError::WrongSlot {
                    found: Some(crate::view::input::Slot::N64),
                    wanted: crate::view::input::Slot::Gamecube,
                },
                Report::Error("source.wrongSlot"),
            ),
            (
                SessionError::WrongSlot {
                    found: None,
                    wanted: crate::view::input::Slot::Dreamcast,
                },
                Report::Error("source.wrongSlot"),
            ),
            (
                SessionError::NotesUnavailable {
                    version: "1.0.0-beta".into(),
                },
                internal,
            ),
            (
                SessionError::DefaultFolderUnavailable(crate::startup::DefaultFolderUnavailable),
                internal,
            ),
        ];
        errors.extend(
            prefs_refusals()
                .into_iter()
                .map(|(error, report)| (SessionError::Prefs(error), report)),
        );
        errors
    }

    /// Every reason the window may refuse to start, independent of the test host.
    fn start_refusals() -> Vec<(StartRefusal, &'static str)> {
        vec![
            (
                StartRefusal::Privilege(Refusal::Elevated),
                "elevated.refused",
            ),
            (StartRefusal::Privilege(Refusal::Root), "root.refused"),
            (
                StartRefusal::Unsupported(Unsupported {
                    native_machine: 0xaa64,
                }),
                "system.unsupported",
            ),
            (
                StartRefusal::WebviewMissing { detail: detail() },
                "webview.missing",
            ),
            (
                StartRefusal::WebviewTooOld {
                    found: WebviewVersion([1, 2, 3, 4]),
                },
                "webview.tooOld",
            ),
            (
                StartRefusal::WindowFailed { detail: detail() },
                "window.failedToStart",
            ),
        ]
    }

    #[test]
    fn every_launch_error_has_its_code() {
        for (error, expected) in launch_errors() {
            assert_eq!(launch(&error), expected, "{error:?}");
            let rule = match &error {
                LaunchError::Receipt(error) => error.rule(),
                LaunchError::Missing { .. } => "gameMissing",
                LaunchError::Start(_) => "start",
            };
            assert_problem(
                &LauncherError::launch(&error),
                expected,
                rule,
                error.to_string(),
                ActionContext::Installation,
                None,
            );
        }
        assert_ne!(
            Report::Error(launch(&LaunchError::Start(denied()))),
            game_start(&GameStartError::Start(denied()))
        );
    }

    #[test]
    fn only_unexpected_game_exits_have_a_problem_code() {
        for unexpected in [false, true] {
            let exit = GameExit {
                code: Some(0),
                signal: None,
                duration: Duration::from_secs(10),
                unexpected,
                tail: Vec::new(),
            };
            assert_eq!(
                game_exit(&exit),
                unexpected.then_some("game.exitedUnexpectedly")
            );
        }
    }

    #[test]
    fn every_session_error_has_its_code() {
        for (error, expected) in session_errors() {
            assert_eq!(session(&error), expected, "{}: {error}", error.rule());
            let Report::Error(code) = expected else {
                panic!("a session refusal has a code");
            };
            assert_problem(
                &LauncherError::session(&error),
                code,
                error.rule(),
                error.to_string(),
                ActionContext::Installation,
                None,
            );
        }
    }

    #[test]
    fn every_start_refusal_has_its_code() {
        for (refused, expected) in start_refusals() {
            assert_eq!(start_refusal(&refused), expected, "{refused:?}");
        }
    }

    /// A view must preserve its library refusal while using actions for where it happened.
    #[track_caller]
    fn assert_problem(
        problem: &LauncherError,
        code: &'static str,
        rule: &'static str,
        detail: String,
        context: ActionContext,
        changes: Option<ChangesView>,
    ) {
        assert_eq!(problem.code, code, "{problem:?}");
        assert_eq!(problem.rule, rule, "{problem:?}");
        assert_eq!(problem.detail, detail, "{problem:?}");
        assert_eq!(problem.actions, actions(code, rule, context), "{problem:?}");
        assert_eq!(problem.changes, changes, "{problem:?}");
    }

    #[test]
    fn every_install_refusal_builds_its_problem_before_and_after_a_job() {
        for (error, report) in install_failures() {
            let Report::Error(code) = report else {
                continue;
            };
            let plan_problem = LauncherError::install_plan(&error);
            assert_problem(
                &plan_problem,
                code,
                error.rule(),
                error.to_string(),
                ActionContext::Destination,
                None,
            );
            let failure = InstallFailure {
                error,
                changes: Changes::Kept,
            };
            let job_problem = LauncherError::install(&failure);
            assert_problem(
                &job_problem,
                code,
                failure.rule(),
                failure.to_string(),
                ActionContext::Destination,
                Some(ChangesView::Kept),
            );
            assert_eq!(plan_problem.args, job_problem.args);
        }
    }

    #[test]
    fn every_source_and_section_refusal_builds_its_problem() {
        for (error, report) in media_refusals() {
            let Report::Error(code) = report else {
                continue;
            };
            assert_problem(
                &LauncherError::media(&error),
                code,
                error.rule(),
                error.to_string(),
                ActionContext::Destination,
                None,
            );
        }
        for (error, report) in sections_refusals() {
            let Report::Error(code) = report else {
                continue;
            };
            let direct = LauncherError::sections(&error);
            assert_problem(
                &direct,
                code,
                error.rule(),
                error.to_string(),
                ActionContext::Destination,
                None,
            );
            let nested = InstallError::Runtime(PayloadError::Sections(error));
            assert_eq!(LauncherError::install_plan(&nested), direct);
        }
    }

    #[test]
    fn every_recovery_refusal_builds_its_problem_with_kept_changes() {
        for (error, report) in recover_failures() {
            let Report::Error(code) = report else {
                continue;
            };
            let rule = if matches!(error, RecoverError::Game(GameUseError::NotWritable { .. })) {
                "executableNotWritable"
            } else {
                error.rule()
            };
            assert_problem(
                &LauncherError::recover(&error),
                code,
                rule,
                error.to_string(),
                ActionContext::Installation,
                Some(ChangesView::Kept),
            );
        }
    }

    #[test]
    fn every_code_has_its_actions() {
        use Action::*;
        let groups: &[(&[&str], &[Action])] = &[
            (
                &[
                    "payload.damaged",
                    "release.incomplete",
                    "release.signatureInvalid",
                    "download.corrupt",
                ],
                &[Retry, OpenReleases, CopyDetails],
            ),
            (
                &[
                    "io.failed",
                    "recover.failed",
                    "expansion.inUse",
                    "update.cleanupPending",
                    "game.probeFailed",
                ],
                &[Retry, CopyDetails],
            ),
            (
                &["space.ranOut", "space.insufficient"],
                &[ChooseFolder, Retry],
            ),
            (
                &[
                    "folder.links",
                    "folder.notDirectory",
                    "folder.notWritable",
                    "folder.ignoresCase",
                    "folder.noexec",
                    "folder.insideInstallation",
                    "path.tooLong",
                ],
                &[ChooseFolder, UseDefaultFolder],
            ),
            (
                &["folder.otherInstaller"],
                &[UseDefaultFolder, ChooseFolder],
            ),
            (
                &["folder.collision"],
                &[UseSuggestedFolder, UseDefaultFolder, ChooseFolder],
            ),
            (&["lock.busy", "game.running"], &[Stop]),
            (
                &[
                    "game.missing",
                    "install.receiptInvalid",
                    "install.otherPlatform",
                    "journal.unreadable",
                ],
                &[ChooseFolder, CopyDetails],
            ),
            (
                &["state.newerLauncher"],
                &[Play, OpenInstalledLauncher, OpenReleases],
            ),
            (&["launcher.older"], &[OpenInstalledLauncher, Play]),
            (
                &[
                    "source.unrecognized",
                    "source.otherGame",
                    "source.otherRevision",
                    "source.unsupportedContainer",
                    "source.archive",
                    "source.incomplete",
                    "source.damaged",
                    "dump.dc.cdi",
                    "dump.hashMismatch",
                ],
                &[ChooseSource],
            ),
            (&["source.wrongSlot"], &[UseInOtherSlot, ChooseSource]),
            (
                &["net.offline", "net.failed", "net.untrustedHost"],
                &[Retry],
            ),
            (
                &[
                    "internal",
                    "update.ownedFileChanged",
                    "update.unownedFile",
                    "update.caseChange",
                    "expansion.baseMissing",
                    "expansion.layoutOutdated",
                    "expansion.foreign",
                    "expansion.toggleConflict",
                    "expansion.damaged",
                    "expansion.playerFilesInside",
                    "expansion.absent",
                ],
                &[CopyDetails],
            ),
            (&["expansion.spaceForRepair"], &[RemoveThenAdd, CopyDetails]),
            (&["game.startFailed"], &[Retry, OpenLog, CopyDetails]),
            (&["game.exitedUnexpectedly"], &[Play, OpenLog, CopyDetails]),
            (
                &[
                    "net.rateLimited",
                    "system.unsupported",
                    "elevated.refused",
                    "root.refused",
                    "webview.missing",
                    "webview.tooOld",
                    "window.failedToStart",
                    "folder.cloudSynced",
                    "folder.protected",
                    "folder.nonAsciiOldWindows",
                    "expansion.shadowed",
                ],
                &[],
            ),
        ];
        let mut covered = BTreeSet::new();
        for &(codes, expected) in groups {
            for &code in codes {
                assert!(covered.insert(code), "duplicate action case: {code}");
                assert_eq!(
                    actions(code, "", ActionContext::Destination),
                    expected,
                    "{code}"
                );
                for context in [ActionContext::Destination, ActionContext::Installation] {
                    let actual = actions(code, "", context);
                    assert_eq!(
                        actual.contains(&Stop),
                        matches!(code, "lock.busy" | "game.running"),
                        "{code}"
                    );
                    for (index, action) in actual.iter().enumerate() {
                        assert!(
                            !actual[..index].contains(action),
                            "duplicate action for {code}"
                        );
                    }
                    let installed_override = matches!(
                        code,
                        "folder.links"
                            | "folder.notWritable"
                            | "space.ranOut"
                            | "space.insufficient"
                    );
                    if context == ActionContext::Installation && !installed_override {
                        assert_eq!(actual, expected, "{code}");
                    }
                }
            }
        }
        assert_eq!(covered, CODES.into_iter().collect());
        for context in [ActionContext::Destination, ActionContext::Installation] {
            for code in ["", "unknown", "source.unknown", "expansion.unknown"] {
                assert!(actions(code, "", context).is_empty(), "{code}");
            }
        }
    }

    #[test]
    fn rule_specific_actions_keep_their_order_and_context() {
        use Action::*;
        for context in [ActionContext::Destination, ActionContext::Installation] {
            for (code, rule, expected) in [
                (
                    "folder.notWritable",
                    "executableNotWritable",
                    &[Retry, CopyDetails][..],
                ),
                ("state.newerLauncher", "newerReceipt", &[OpenReleases]),
                (
                    "launcher.older",
                    "recoverUpdate",
                    &[OpenReleases, ChooseFolder, CopyDetails],
                ),
                ("game.probeFailed", "probeRefused", &[Retry, CopyDetails]),
                ("game.probeFailed", "probeFailed", &[]),
            ] {
                assert_eq!(actions(code, rule, context), expected, "{code}/{rule}");
            }
        }
        assert_eq!(
            actions(
                "folder.notDirectory",
                "unreachable",
                ActionContext::Installation
            ),
            &[Retry, ChooseFolder, CopyDetails]
        );
        assert_eq!(
            actions(
                "folder.notDirectory",
                "unreachable",
                ActionContext::Destination
            ),
            &[ChooseFolder, UseDefaultFolder]
        );
    }

    #[test]
    fn a_refusal_inside_an_installation_never_offers_another_folder() {
        let update_errors = [
            UpdateError::Links { path: path() },
            UpdateError::Game(GameUseError::NotWritable { path: path() }),
            UpdateError::Files(FilesError::Io {
                path: path(),
                source: io::ErrorKind::StorageFull.into(),
            }),
            UpdateError::Space {
                needed: 4096,
                available: 2048,
            },
        ];
        let expansion_errors = [
            ExpansionError::Links { path: path() },
            ExpansionError::Game(GameUseError::NotWritable { path: path() }),
            ExpansionError::Files(FilesError::Io {
                path: path(),
                source: io::ErrorKind::StorageFull.into(),
            }),
            ExpansionError::Space {
                needed: 4096,
                available: 2048,
            },
        ];
        let refusals = update_errors
            .iter()
            .map(|error| (update(error), error.rule()))
            .chain(
                expansion_errors
                    .iter()
                    .map(|error| (expansion(error), error.rule())),
            );
        for (report, rule) in refusals {
            let Report::Error(code) = report else {
                panic!("a refusal was cancelled")
            };
            assert_eq!(
                actions(code, rule, ActionContext::Installation),
                &[Action::Retry, Action::CopyDetails],
                "{code}/{rule}"
            );
            assert!(
                actions(code, rule, ActionContext::Destination).contains(&Action::ChooseFolder),
                "{code}/{rule}"
            );
        }
    }

    /// One finding of every kind that refuses an install into a folder, with its code: the host
    /// check's as a plan lists it among the folder's.
    fn blockers() -> Vec<(Blocker, &'static str)> {
        let unsupported = Unsupported {
            native_machine: ARM64_MACHINE,
        };
        vec![
            (Blocker::from(unsupported), "system.unsupported"),
            (
                Blocker::ReservedName {
                    name: ALPHA_NAMES[0],
                },
                "folder.otherInstaller",
            ),
            (Blocker::Unreachable { path: path() }, "folder.notDirectory"),
            (
                Blocker::NotDirectory { path: path() },
                "folder.notDirectory",
            ),
            (Blocker::Links { path: path() }, "folder.links"),
            (
                Blocker::InsideInstallation { path: path() },
                "folder.insideInstallation",
            ),
            (
                Blocker::OtherInstaller {
                    markers: vec![ALPHA_NAMES[0]],
                },
                "folder.otherInstaller",
            ),
            (
                Blocker::Collision {
                    names: vec!["Gauntlet".into()],
                },
                "folder.collision",
            ),
            (
                Blocker::TooLong {
                    units: MAX_INSTALL_ROOT_UTF16 + 1,
                },
                "path.tooLong",
            ),
            (Blocker::NotWritable { path: path() }, "folder.notWritable"),
            (Blocker::IgnoresCase { path: path() }, "folder.ignoresCase"),
            (Blocker::Noexec { path: path() }, "folder.noexec"),
            (
                Blocker::Space {
                    needed: 2,
                    available: 1,
                },
                "space.insufficient",
            ),
        ]
    }

    /// One warning of every kind of a folder an install may still go into, with its code: a
    /// destination in each known folder, and each expansion's Legends copy.
    fn warnings() -> Vec<(Warning, &'static str)> {
        let mut warnings = vec![
            (Warning::CloudSynced { path: path() }, "folder.cloudSynced"),
            (
                Warning::NonAsciiOldWindows {
                    build: OLD_WINDOWS_BUILD,
                },
                "folder.nonAsciiOldWindows",
            ),
        ];
        warnings.extend(KNOWN_FOLDERS.map(|folder| {
            let path = path();
            (Warning::Protected { folder, path }, "folder.protected")
        }));
        warnings.extend(Expansion::ALL.map(|expansion| {
            let levels = path();
            let copy = Warning::LegendsCopy { expansion, levels };
            (copy, "expansion.shadowed")
        }));
        warnings
    }

    /// One failure of every kind that judging a folder meets, with its code: the system's refusal
    /// to look once for each of its answers to a write, and a refusal of the launcher's file
    /// operations once for each of theirs.
    fn destination_failures() -> Vec<(DestinationError, &'static str)> {
        let mut failures: Vec<(DestinationError, &'static str)> = write_failures()
            .into_iter()
            .map(|(source, _)| {
                let path = path();
                (DestinationError::Io { path, source }, "io.failed")
            })
            .collect();
        failures.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (DestinationError::Files(error), code)),
        );
        failures
    }

    /// One failure of every kind a fresh install meets, with what each reports: every finding,
    /// failure to judge the folder, reader's refusal, refused runtime, refusal of the launcher
    /// file's sections, of the lock and of a file operation; a staged copy of a runtime's file
    /// whose writer would not take it once for each of the system's answers; a disc icon refused
    /// by every rule of its format, for its frame, and, once for each of the system's answers, for
    /// the executable it was to be set into; the install's own write once for each of the
    /// system's answers; a refused record; and a cancel.
    fn install_failures() -> Vec<(InstallError, Report)> {
        let mut failures: Vec<(InstallError, Report)> = blockers()
            .into_iter()
            .map(|(finding, code)| (InstallError::Blocked(finding), Report::Error(code)))
            .collect();
        failures.extend(
            destination_failures()
                .into_iter()
                .map(|(error, code)| (InstallError::Destination(error), Report::Error(code))),
        );
        failures.extend(
            media_refusals()
                .into_iter()
                .map(|(error, report)| (InstallError::Image(error), report)),
        );
        failures.extend(FINGERPRINT_RULES.map(|rule| {
            let error = InstallError::Fingerprint {
                path: "Gauntlet/PDATA/WAR.WAD".into(),
                rule,
            };
            (error, Report::Error("dump.hashMismatch"))
        }));
        failures.extend(TPL_RULES.into_iter().map(|(rule, code)| {
            let error = MediaError::Tpl {
                rule,
                detail: detail(),
            };
            (
                InstallError::Icon(IconError::Tpl(error)),
                Report::Error(code),
            )
        }));
        failures.push((
            InstallError::Icon(IconError::Decoded),
            Report::Error("source.damaged"),
        ));
        // Setting the icon in rewrites the executable, and reading it back writes it through to
        // its disk: each reports what the system answered, as the install's writes do.
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (
                InstallError::Icon(IconError::Embed { path, source }),
                Report::Error(code),
            )
        }));
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (
                InstallError::Icon(IconError::Rehash { path, source }),
                Report::Error(code),
            )
        }));
        failures.extend(
            payload_refusals()
                .into_iter()
                .map(|(error, report)| (InstallError::Runtime(error), report)),
        );
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let error = InstallError::Runtime(PayloadError::Io(source));
            (error, Report::Error(code))
        }));
        failures.extend(
            sections_refusals()
                .into_iter()
                .map(|(error, report)| (InstallError::Launcher(error), report)),
        );
        failures.extend(
            lock_refusals()
                .into_iter()
                .map(|(error, code)| (InstallError::Lock(error), Report::Error(code))),
        );
        failures.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (InstallError::Files(error), Report::Error(code))),
        );
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (InstallError::Io { path, source }, Report::Error(code))
        }));
        failures.push((InstallError::Record { source: denied() }, FAILED));
        failures.push((InstallError::Cancelled, Report::Cancelled));
        failures
    }

    /// One failure of every kind a recovery meets, with its code: every refusal of the lock and of
    /// a file operation, a later launcher's state, a journal that cannot be read and one that does
    /// not match the folder, and the system's refusal to look once for each of its answers to a
    /// write.
    fn recovery_failures() -> Vec<(RecoveryError, &'static str)> {
        let mut failures: Vec<(RecoveryError, &'static str)> = lock_refusals()
            .into_iter()
            .map(|(error, code)| (RecoveryError::Lock(error), code))
            .collect();
        failures.extend([
            (RecoveryError::NewerLauncher, "state.newerLauncher"),
            (
                RecoveryError::JournalUnreadable { detail: detail() },
                "journal.unreadable",
            ),
            (
                RecoveryError::Inconsistent { detail: detail() },
                "recover.failed",
            ),
        ]);
        failures.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (RecoveryError::Files(error), code)),
        );
        failures.extend(write_failures().into_iter().map(|(source, _)| {
            let path = path();
            (RecoveryError::Io { path, source }, "io.failed")
        }));
        failures
    }

    /// Every kind of thing that goes wrong in an install that stands, with its code: a probe of a
    /// game that ended with a status, of one that ended with none, and of one that did not start.
    fn notices() -> Vec<(InstallNotice, &'static str)> {
        vec![
            (
                InstallNotice::ProbeFailed {
                    status: Some(2),
                    first_line: Some("usage".into()),
                    stderr_tail: "unknown option".into(),
                    start_error: None,
                },
                "game.probeFailed",
            ),
            (
                InstallNotice::ProbeFailed {
                    status: None,
                    first_line: None,
                    stderr_tail: String::new(),
                    start_error: None,
                },
                "game.probeFailed",
            ),
            (
                InstallNotice::ProbeFailed {
                    status: None,
                    first_line: None,
                    stderr_tail: String::new(),
                    start_error: Some(detail()),
                },
                "game.probeFailed",
            ),
            (InstallNotice::NotRecorded { detail: detail() }, "io.failed"),
            (InstallNotice::CleanupLeft { detail: detail() }, "io.failed"),
        ]
    }

    /// Every kind of thing that goes wrong in an update that stands, with its code: a probe of a
    /// staged game that ended with a status, of one that ended with none, and of one that did not
    /// start.
    fn update_notices() -> Vec<(UpdateNotice, &'static str)> {
        vec![
            (
                UpdateNotice::ProbeFailed {
                    status: Some(2),
                    first_line: Some("usage".into()),
                    stderr_tail: "unknown option".into(),
                    start_error: None,
                },
                "game.probeFailed",
            ),
            (
                UpdateNotice::ProbeFailed {
                    status: None,
                    first_line: None,
                    stderr_tail: String::new(),
                    start_error: None,
                },
                "game.probeFailed",
            ),
            (
                UpdateNotice::ProbeFailed {
                    status: None,
                    first_line: None,
                    stderr_tail: String::new(),
                    start_error: Some(detail()),
                },
                "game.probeFailed",
            ),
            (UpdateNotice::CleanupLeft { detail: detail() }, "io.failed"),
        ]
    }

    /// Every kind of thing that goes wrong in a change to an expansion that stands, or that the
    /// player should know of it, with its code: a cleanup that stopped part-way, and another copy
    /// of the expansion's maps the game would use first, in every place but the launcher's tree.
    fn expansion_notices() -> Vec<(ExpansionNotice, &'static str)> {
        let mut notices = vec![(
            ExpansionNotice::CleanupLeft { detail: detail() },
            "io.failed",
        )];
        let places = [
            CopyPlace::GameFolder,
            CopyPlace::InstallationAssets,
            CopyPlace::Installation,
            CopyPlace::Above,
            CopyPlace::Elsewhere,
        ];
        notices.extend(places.map(|place| {
            let used = UsedCopy {
                levels: path(),
                place,
                maps: 2,
            };
            (ExpansionNotice::Shadowed(used), "expansion.shadowed")
        }));
        notices
    }

    /// The name of a staging an install made.
    fn staging_name() -> String {
        format!("{INSTALL_STAGING_PREFIX}AbC123xy")
    }

    /// The sections of a launcher file of the launcher's version that carries the standard
    /// runtime of the system the tests run on.
    fn launcher() -> Sections<io::Cursor<Vec<u8>>> {
        let platform =
            Platform::of_this_build().expect("a release is built for the system the tests run on");
        let runtime = RuntimeFiles::standard(platform.as_str(), VERSION).zip();
        let mut file = tiny_elf();
        append_sections(&mut file, &[(RUNTIME_SECTION, &runtime)], 0);
        Sections::find(io::Cursor::new(file))
            .expect("the tests' launcher file keeps the sections' rules")
            .expect("the tests' launcher file carries sections")
    }

    /// What installing the disc with an icon, kept in `source`, and the standard runtime into
    /// `destination` fails with, the job asked to stop before it begins when `cancelled`.
    #[track_caller]
    fn install_failure(source: &Path, destination: &Path, cancelled: bool) -> InstallFailure {
        let path = source.join("game.iso");
        std::fs::write(&path, icon_iso()).unwrap();
        let mut image = GameCubeImage::open(&path).unwrap();
        let mut launcher = launcher();
        let trust = DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap();
        let plan = plan_install(&mut image, &mut launcher, destination, VERSION, &trust).unwrap();
        let cancel = Cancel::default();
        if cancelled {
            cancel.cancel();
        }
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        install_game(&plan, &mut image, &mut launcher, &mut Unrecorded, &job).unwrap_err()
    }

    /// What recovering the folder `root` for the launcher of the tests' version fails with.
    #[track_caller]
    fn recovery_failure(root: &Path) -> RecoveryError {
        let running = Version::parse(VERSION).unwrap();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        recover_install(root, &running, &mut Unrecorded, &job).unwrap_err()
    }

    /// The codes of what judging `chosen` finds refusing an install of `names` that needs `needed`
    /// bytes there, in the order found.
    #[track_caller]
    fn blocker_codes(chosen: &Path, names: &[RelPath], needed: u64) -> Vec<&'static str> {
        let report = judge_destination(chosen, names, needed).unwrap();
        report.blockers.iter().map(blocker).collect()
    }

    /// What the system answers a write that found the disk full or the quota spent, or that it
    /// refused, with the code each reports.
    fn write_failures() -> [(io::Error, &'static str); 3] {
        [
            (io::ErrorKind::StorageFull.into(), "space.ranOut"),
            (io::ErrorKind::QuotaExceeded.into(), "space.ranOut"),
            (denied(), "io.failed"),
        ]
    }

    /// A disc's file, by its path in the disc's tree, as a refused copy of it names it.
    fn disc_file() -> RelPath {
        RelPath::parse("DISK.ROM", &DISC_NAMES).expect("a disc's file name")
    }

    /// What the JSON reader finds in a file cut short.
    fn json_refusal() -> serde_json::Error {
        serde_json::from_str::<serde_json::Value>("{").expect_err("an object cut short")
    }

    /// One failure of every kind a reader of a dump meets, with what each reports: a copy whose
    /// writer would not take it once for each of the system's answers, and a refusal by every
    /// rule of each format, a disc icon's included.
    fn media_refusals() -> Vec<(MediaError, Report)> {
        let mut refusals = vec![
            (
                MediaError::Io {
                    path: path(),
                    source: denied(),
                },
                FAILED,
            ),
            // A dump that cannot be read is `io.failed` whatever the system answered: only a
            // write runs out of room.
            (
                MediaError::Io {
                    path: path(),
                    source: io::ErrorKind::StorageFull.into(),
                },
                FAILED,
            ),
            (MediaError::Cancelled, Report::Cancelled),
        ];
        refusals.extend(write_failures().into_iter().map(|(source, code)| {
            let file = disc_file();
            (MediaError::Write { file, source }, Report::Error(code))
        }));
        refusals.extend(ROM_RULES.into_iter().map(|(rule, code)| {
            let detail = detail();
            (MediaError::Rom { rule, detail }, Report::Error(code))
        }));
        refusals.extend(DISC_RULES.into_iter().map(|(rule, code)| {
            let detail = detail();
            (MediaError::Disc { rule, detail }, Report::Error(code))
        }));
        refusals.extend(GAMECUBE_RULES.into_iter().map(|(rule, code)| {
            let detail = detail();
            (MediaError::GameCube { rule, detail }, Report::Error(code))
        }));
        refusals.extend(TPL_RULES.into_iter().map(|(rule, code)| {
            let detail = detail();
            (MediaError::Tpl { rule, detail }, Report::Error(code))
        }));
        refusals
    }

    /// One refusal of every kind the launcher's file operations meet, with its code: a write once
    /// for each of the system's answers.
    fn files_refusals() -> Vec<(FilesError, &'static str)> {
        let mut refusals: Vec<(FilesError, &'static str)> = write_failures()
            .into_iter()
            .map(|(source, code)| {
                let path = path();
                (FilesError::Io { path, source }, code)
            })
            .collect();
        refusals.extend([
            (FilesError::Link { path: path() }, "io.failed"),
            (
                FilesError::TooLarge {
                    path: path(),
                    limit: 7,
                },
                "io.failed",
            ),
            (
                FilesError::Json {
                    path: path(),
                    source: json_refusal(),
                },
                "io.failed",
            ),
            (FilesError::Exists { path: path() }, "folder.collision"),
            (FilesError::NotRoot { name: name() }, "io.failed"),
        ]);
        refusals
    }

    /// Preferences add only the busy lock; file refusals keep the same codes as other writes.
    fn prefs_refusals() -> Vec<(crate::prefs::PrefsError, Report)> {
        let mut refusals = vec![(crate::prefs::PrefsError::Busy, Report::Error("io.failed"))];
        refusals.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (crate::prefs::PrefsError::Files(error), Report::Error(code))),
        );
        refusals
    }

    #[test]
    fn every_preferences_error_has_its_code() {
        for (error, expected) in prefs_refusals() {
            assert_eq!(super::prefs(&error), expected, "{}: {error}", error.rule());
        }
    }

    /// One refusal of every kind a change of an installation's launch settings gets, with its
    /// code: the lock's and the receipt's each, a later launcher's stamp, and the file's own.
    fn launch_settings_refusals() -> Vec<(LaunchSettingsError, &'static str)> {
        let mut refusals: Vec<(LaunchSettingsError, &'static str)> = lock_refusals()
            .into_iter()
            .map(|(error, code)| (LaunchSettingsError::Lock(error), code))
            .collect();
        refusals.extend(
            receipt_refusals()
                .into_iter()
                .map(|(error, code)| (LaunchSettingsError::Receipt(error), code)),
        );
        refusals.push((
            LaunchSettingsError::NewerLauncher {
                found: "launch.ini (schema \"2\", minLauncher missing)".into(),
            },
            "state.newerLauncher",
        ));
        refusals.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (LaunchSettingsError::Files(error), code)),
        );
        refusals
    }

    #[test]
    fn every_launch_settings_refusal_has_its_code() {
        for (error, expected) in launch_settings_refusals() {
            assert_eq!(
                launch_settings(&error),
                Report::Error(expected),
                "{}: {error}",
                error.rule()
            );
        }
        // The file's own read refuses a link, and its bound, as `io.failed`, as any state file's do.
        for error in [
            FilesError::Link { path: path() },
            FilesError::TooLarge {
                path: path(),
                limit: gdl_install::MAX_LAUNCH_SETTINGS_LEN,
            },
        ] {
            assert_eq!(
                launch_settings(&LaunchSettingsError::Files(error)),
                Report::Error("io.failed")
            );
        }
    }

    /// One failure of every kind an extraction meets, with what each reports: a reader's, the
    /// staging's and a refused dump's once each, a staged file's write once for each of the
    /// system's answers, and the extraction's own by every rule.
    fn extract_refusals() -> Vec<(ExtractError, Report)> {
        let damaged = Report::Error("source.damaged");
        let mismatch = Report::Error("dump.hashMismatch");
        let mut refusals = vec![
            (
                ExtractError::Media(MediaError::Disc {
                    rule: DiscRule::SectorEdc,
                    detail: detail(),
                }),
                damaged,
            ),
            (
                ExtractError::Files(FilesError::Exists { path: path() }),
                Report::Error("folder.collision"),
            ),
            (
                ExtractError::Refused {
                    refusal: DumpRefusal::OtherRevision,
                },
                Report::Error("source.otherRevision"),
            ),
            (
                ExtractError::Changed {
                    path: "disc/SIZES.ROM".into(),
                },
                mismatch,
            ),
            (ExtractError::Cancelled, Report::Cancelled),
        ];
        refusals.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (ExtractError::Io { path, source }, Report::Error(code))
        }));
        let trees = [
            TreeRule::Duplicate,
            TreeRule::FolderCase,
            TreeRule::Conflict,
        ];
        refusals.extend(trees.map(|rule| {
            let detail = detail();
            (ExtractError::Tree { rule, detail }, damaged)
        }));
        let natives = [
            NativeRule::TableMissing,
            NativeRule::TooLarge,
            NativeRule::DiskTruncated,
        ];
        refusals.extend(natives.map(|rule| {
            let detail = detail();
            (ExtractError::Native { rule, detail }, damaged)
        }));
        refusals.extend(FINGERPRINT_RULES.map(|rule| {
            let path = "disc/DISK.ROM".into();
            (ExtractError::Fingerprint { path, rule }, mismatch)
        }));
        refusals
    }

    /// One failure of every kind a check of an expansion's tree meets, with what each reports: a
    /// refused read once for each answer the system gives a refused write, since a check writes
    /// nothing and so never runs out of room.
    fn verify_refusals() -> Vec<(VerifyError, Report)> {
        let damaged = Report::Error("expansion.damaged");
        let mut refusals = vec![
            (
                VerifyError::Links { path: path() },
                Report::Error("folder.links"),
            ),
            (
                VerifyError::Manifest {
                    path: path(),
                    detail: detail(),
                },
                damaged,
            ),
            (VerifyError::TooLarge { path: path() }, damaged),
            (VerifyError::Cancelled, Report::Cancelled),
        ];
        refusals.extend(write_failures().into_iter().map(|(source, _)| {
            let path = path();
            (VerifyError::Io { path, source }, FAILED)
        }));
        refusals
    }

    /// One refusal of every kind an extraction into a new folder meets, with what each reports: the
    /// output's place by every rule, a dump of the wrong console or refused for its container, a
    /// reader's, the extraction's and the staging's failure once each, and a stop the job asked
    /// for, which is the extraction's whichever part of it heeded it.
    fn extraction_refusals() -> Vec<(ExtractionError, Report)> {
        let not_directory = Report::Error("folder.notDirectory");
        let name = output_name(Path::new("n64.")).expect_err("a name ending in a dot");
        vec![
            (name, not_directory),
            (
                ExtractionError::OutputParent { path: path() },
                not_directory,
            ),
            (
                ExtractionError::OutputExists { path: path() },
                Report::Error("folder.collision"),
            ),
            (
                ExtractionError::OutputLinks { path: path() },
                Report::Error("folder.links"),
            ),
            (
                ExtractionError::InsideInstallation { path: path() },
                Report::Error("folder.insideInstallation"),
            ),
            (
                ExtractionError::OtherInstallation {
                    path: path(),
                    name: "installation.json",
                },
                Report::Error("folder.otherInstaller"),
            ),
            (
                ExtractionError::Io {
                    path: path(),
                    source: denied(),
                },
                FAILED,
            ),
            (
                ExtractionError::WrongSlot {
                    found: Some(Console::Dreamcast),
                    wanted: Expansion::N64,
                },
                Report::Error("source.wrongSlot"),
            ),
            (
                ExtractionError::Refused {
                    refusal: DumpRefusal::Cdi,
                },
                Report::Error("dump.dc.cdi"),
            ),
            (
                ExtractionError::Media(MediaError::Rom {
                    rule: RomRule::Header,
                    detail: detail(),
                }),
                Report::Error("source.incomplete"),
            ),
            (
                ExtractionError::Extract(ExtractError::Native {
                    rule: NativeRule::TableMissing,
                    detail: detail(),
                }),
                Report::Error("source.damaged"),
            ),
            (
                ExtractionError::Files(FilesError::Link { path: path() }),
                FAILED,
            ),
            (
                ExtractionError::Extract(ExtractError::Cancelled),
                Report::Cancelled,
            ),
        ]
    }

    /// One failure of every kind that reading the release feed, checking a release or downloading
    /// one of its files meets, with what each reports: a spent limit with and without its end, a
    /// downloaded file that could not be written once for each of the system's answers, and a
    /// cancel.
    fn release_failures() -> Vec<(ReleaseError, Report)> {
        let failed = Report::Error("net.failed");
        let limited = Report::Error("net.rateLimited");
        let incomplete = Report::Error("release.incomplete");
        let corrupt = Report::Error("download.corrupt");
        let mut failures = vec![
            (
                ReleaseError::Offline { detail: detail() },
                Report::Error("net.offline"),
            ),
            (ReleaseError::Failed { detail: detail() }, failed),
            (
                ReleaseError::Status {
                    status: 404,
                    url: feed_url(),
                },
                failed,
            ),
            (
                ReleaseError::RateLimited {
                    reset_at: Some(RATE_LIMIT_RESET),
                },
                limited,
            ),
            (ReleaseError::RateLimited { reset_at: None }, limited),
            (
                ReleaseError::UntrustedHost {
                    url: "http://github.com/file".into(),
                },
                Report::Error("net.untrustedHost"),
            ),
            (ReleaseError::Redirects { url: feed_url() }, failed),
            (ReleaseError::ResponseTooLarge, failed),
            (ReleaseError::InvalidResponse { detail: detail() }, failed),
            (
                ReleaseError::AssetList {
                    tag: "v1.0.0-beta".into(),
                },
                failed,
            ),
            (ReleaseError::TooManyReleases, failed),
            (ReleaseError::Incomplete { asset: asset() }, incomplete),
            (ReleaseError::Ambiguous { asset: asset() }, incomplete),
            (ReleaseError::Oversize { asset: asset() }, corrupt),
            (ReleaseError::Corrupt { asset: asset() }, corrupt),
            (ReleaseError::ChecksumList { detail: detail() }, incomplete),
            (
                ReleaseError::ChecksumMismatch { asset: asset() },
                incomplete,
            ),
            (
                ReleaseError::Signature { detail: detail() },
                Report::Error("release.signatureInvalid"),
            ),
            (ReleaseError::Proxy { detail: detail() }, failed),
            (ReleaseError::Cancelled, Report::Cancelled),
        ];
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (ReleaseError::Io { path, source }, Report::Error(code))
        }));
        failures
    }

    /// One failure of every kind that recovering the jobs left in a folder meets, with what each
    /// reports: every refusal of the lock, of the look at whether the game runs and of a file
    /// operation, every failure of the fresh install's part, a later and an older launcher, an
    /// update's journal that cannot be read and one that does not match the folder, the system's
    /// refusal to look once for each of its answers to a write, and a cancel during a hold.
    fn recover_failures() -> Vec<(RecoverError, Report)> {
        let mut failures: Vec<(RecoverError, Report)> = lock_refusals()
            .into_iter()
            .map(|(error, code)| (RecoverError::Lock(error), Report::Error(code)))
            .collect();
        failures.extend(
            game_use_refusals()
                .into_iter()
                .map(|(error, code)| (RecoverError::Game(error), Report::Error(code))),
        );
        failures.extend(
            recovery_failures()
                .into_iter()
                .map(|(error, code)| (RecoverError::Install(error), Report::Error(code))),
        );
        failures.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (RecoverError::Files(error), Report::Error(code))),
        );
        failures.extend([
            (RecoverError::Cancelled, Report::Cancelled),
            (
                RecoverError::NewerLauncher,
                Report::Error("state.newerLauncher"),
            ),
            (
                RecoverError::OlderLauncher {
                    running: VERSION.into(),
                    installed: NEXT.into(),
                },
                Report::Error("launcher.older"),
            ),
            (
                RecoverError::UpdateJournalUnreadable { detail: detail() },
                Report::Error("journal.unreadable"),
            ),
            (
                RecoverError::UpdateInconsistent { detail: detail() },
                Report::Error("recover.failed"),
            ),
        ]);
        failures.extend(write_failures().into_iter().map(|(source, _)| {
            let path = path();
            (RecoverError::Io { path, source }, FAILED)
        }));
        failures
    }

    /// One failure of every kind that planning or making an update meets, with what each reports:
    /// every refusal of the lock, of the recovery made first, of the receipt, of the launcher
    /// file's sections, of the runtime, of a release's files, of the look at whether the game runs
    /// and of a file operation; a staged copy of a runtime's file whose writer would not take it,
    /// the disc's icon refused for the executable it was to be set into, and the update's own
    /// write, each once for each of the system's answers; the icon refused by every rule of its
    /// format and for its frame; every refusal of the update's own; and a cancel.
    fn update_failures() -> Vec<(UpdateError, Report)> {
        let mut failures: Vec<(UpdateError, Report)> = lock_refusals()
            .into_iter()
            .map(|(error, code)| (UpdateError::Lock(error), Report::Error(code)))
            .collect();
        failures.extend(
            recover_failures()
                .into_iter()
                .map(|(error, report)| (UpdateError::Recover(error), report)),
        );
        failures.extend(
            receipt_refusals()
                .into_iter()
                .map(|(error, code)| (UpdateError::Receipt(error), Report::Error(code))),
        );
        failures.extend(
            sections_refusals()
                .into_iter()
                .map(|(error, report)| (UpdateError::Source(error), report)),
        );
        failures.extend(
            payload_refusals()
                .into_iter()
                .map(|(error, report)| (UpdateError::Runtime(error), report)),
        );
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let error = UpdateError::Runtime(PayloadError::Io(source));
            (error, Report::Error(code))
        }));
        failures.extend(
            release_failures()
                .into_iter()
                .map(|(error, report)| (UpdateError::Release(error), report)),
        );
        failures.extend(
            game_use_refusals()
                .into_iter()
                .map(|(error, code)| (UpdateError::Game(error), Report::Error(code))),
        );
        failures.extend(TPL_RULES.into_iter().map(|(rule, code)| {
            let error = MediaError::Tpl {
                rule,
                detail: detail(),
            };
            (
                UpdateError::Icon(IconError::Tpl(error)),
                Report::Error(code),
            )
        }));
        failures.push((
            UpdateError::Icon(IconError::Decoded),
            Report::Error("source.damaged"),
        ));
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (
                UpdateError::Icon(IconError::Embed { path, source }),
                Report::Error(code),
            )
        }));
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (
                UpdateError::Icon(IconError::Rehash { path, source }),
                Report::Error(code),
            )
        }));
        failures.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (UpdateError::Files(error), Report::Error(code))),
        );
        failures.extend(write_failures().into_iter().map(|(source, code)| {
            let path = path();
            (UpdateError::Io { path, source }, Report::Error(code))
        }));
        let refused = [
            (UpdateError::NewerLauncher, "state.newerLauncher"),
            (
                UpdateError::OlderLauncher {
                    running: VERSION.into(),
                    installed: NEXT.into(),
                },
                "launcher.older",
            ),
            (UpdateError::CleanupPending, "update.cleanupPending"),
            (
                UpdateError::SourceMismatch { detail: detail() },
                "release.incomplete",
            ),
            (
                UpdateError::Archive { detail: detail() },
                "release.incomplete",
            ),
            (
                UpdateError::InstalledNames { name: name() },
                "install.receiptInvalid",
            ),
            (
                UpdateError::CaseChange {
                    old: "data/config.json".into(),
                    new: "data/Config.json".into(),
                },
                "update.caseChange",
            ),
            (UpdateError::Unowned { name: name() }, "update.unownedFile"),
            (UpdateError::Links { path: path() }, "folder.links"),
            (
                UpdateError::OwnedFileChanged { name: name() },
                "update.ownedFileChanged",
            ),
            (
                UpdateError::Space {
                    needed: 2,
                    available: 1,
                },
                "space.insufficient",
            ),
            (
                UpdateError::ProbeRefused { detail: detail() },
                "game.probeFailed",
            ),
            (
                UpdateError::JournalTooLarge {
                    limit: MAX_JSON_LEN,
                },
                "payload.damaged",
            ),
            (UpdateError::Changed { name: name() }, "recover.failed"),
            (
                UpdateError::Inconsistent { detail: detail() },
                "recover.failed",
            ),
        ];
        failures.extend(
            refused
                .into_iter()
                .map(|(error, code)| (error, Report::Error(code))),
        );
        failures.push((UpdateError::Cancelled, Report::Cancelled));
        failures
    }

    /// One failure of every kind that planning or making a change to an expansion meets, with
    /// what each reports: every refusal of the lock, of the look at whether the game runs, of the
    /// recovery made first, of a reader, of the dump's check or extraction, of a check of a tree
    /// and of a file operation; the expansion's interrupted change left for every reason, a dump
    /// refused for every container and identity, the player's files of every kind inside what the
    /// change moves, and the system's refusal to look or change once for each of its answers to a
    /// write; every refusal of the change's own; and a cancel.
    fn expansion_failures() -> Vec<(ExpansionError, Report)> {
        let mut failures: Vec<(ExpansionError, Report)> = lock_refusals()
            .into_iter()
            .map(|(error, code)| (ExpansionError::Lock(error), Report::Error(code)))
            .collect();
        failures.extend(
            game_use_refusals()
                .into_iter()
                .map(|(error, code)| (ExpansionError::Game(error), Report::Error(code))),
        );
        failures.extend(
            recover_failures()
                .into_iter()
                .map(|(error, report)| (ExpansionError::Recover(error), report)),
        );
        failures.extend(EXPANSION_REFUSALS.map(|(refusal, code)| {
            let detail = detail();
            (
                ExpansionError::Left { refusal, detail },
                Report::Error(code),
            )
        }));
        failures.extend(
            media_refusals()
                .into_iter()
                .map(|(error, report)| (ExpansionError::Dump(error), report)),
        );
        failures.extend(
            DUMP_REFUSALS
                .map(|(refusal, code)| (ExpansionError::Refused { refusal }, Report::Error(code))),
        );
        failures.extend(
            extract_refusals()
                .into_iter()
                .map(|(error, report)| (ExpansionError::Extract(error), report)),
        );
        failures.extend(
            verify_refusals()
                .into_iter()
                .map(|(error, report)| (ExpansionError::Verify(error), report)),
        );
        failures.extend(
            files_refusals()
                .into_iter()
                .map(|(error, code)| (ExpansionError::Files(error), Report::Error(code))),
        );
        failures.extend(write_failures().map(|(source, code)| {
            let path = path();
            (ExpansionError::Io { path, source }, Report::Error(code))
        }));
        failures.extend(PlayerFiles::ALL.map(|what| {
            let error = ExpansionError::PlayerFilesInside { what, path: path() };
            (error, Report::Error("expansion.playerFilesInside"))
        }));
        let refused = [
            (
                ExpansionError::Base { detail: detail() },
                "expansion.baseMissing",
            ),
            (ExpansionError::NewerLauncher, "state.newerLauncher"),
            (
                ExpansionError::OlderLauncher {
                    running: VERSION.into(),
                    installed: NEXT.into(),
                },
                "launcher.older",
            ),
            (ExpansionError::NewerReceipt, "state.newerLauncher"),
            (
                ExpansionError::TooLong {
                    units: MAX_INSTALL_ROOT_UTF16 + 1,
                },
                "path.tooLong",
            ),
            (ExpansionError::Links { path: path() }, "folder.links"),
            (ExpansionError::Present { path: path() }, "folder.collision"),
            (ExpansionError::Absent { path: path() }, "expansion.absent"),
            (
                ExpansionError::Foreign { path: path() },
                "expansion.foreign",
            ),
            (ExpansionError::Conflict, "expansion.toggleConflict"),
            (
                ExpansionError::ReceiptUnreadable { detail: detail() },
                "expansion.damaged",
            ),
            (ExpansionError::OtherVolume { path: path() }, "io.failed"),
            (
                ExpansionError::WrongSlot {
                    found: Some(Console::Dreamcast),
                },
                "source.wrongSlot",
            ),
            (
                ExpansionError::WrongSlot { found: None },
                "source.wrongSlot",
            ),
            (
                ExpansionError::TooManyTracks { tracks: 100 },
                "source.damaged",
            ),
            (ExpansionError::Damaged { damage: 2 }, "expansion.damaged"),
            (
                ExpansionError::Space {
                    needed: 2,
                    available: 1,
                },
                "space.insufficient",
            ),
            (
                ExpansionError::SpaceForRepair {
                    needed: 3,
                    available: 1,
                    freed: 2,
                },
                "expansion.spaceForRepair",
            ),
            (ExpansionError::InUse { path: path() }, "expansion.inUse"),
            (ExpansionError::Taken { path: path() }, "recover.failed"),
            (
                ExpansionError::Inconsistent { detail: detail() },
                "recover.failed",
            ),
        ];
        failures.extend(
            refused
                .into_iter()
                .map(|(error, code)| (error, Report::Error(code))),
        );
        failures.push((ExpansionError::Cancelled, Report::Cancelled));
        failures
    }

    /// Exercises the real builders over every refusal roster, without opening any paths.
    pub(crate) fn argument_cases() -> Vec<crate::view::Finding> {
        use crate::error::ArgValue;
        use crate::view::Finding;

        fn finding(problem: LauncherError) -> Finding {
            Finding {
                code: problem.code,
                rule: problem.rule,
                args: problem.args,
            }
        }

        fn extend<E>(
            result: &mut Vec<Finding>,
            errors: Vec<(E, Report)>,
            build: impl Fn(&E) -> LauncherError,
        ) {
            for (error, report) in errors {
                if let Report::Error(code) = report {
                    let problem = build(&error);
                    assert_eq!(problem.code, code);
                    result.push(finding(problem));
                }
            }
        }

        let mut result = Vec::new();
        extend(&mut result, install_failures(), LauncherError::install_plan);
        extend(&mut result, update_failures(), LauncherError::update_plan);
        extend(&mut result, recover_failures(), LauncherError::recover);
        for expansion in Expansion::ALL {
            extend(&mut result, expansion_failures(), |error| {
                LauncherError::expansion_plan(error, expansion)
            });
        }
        extend(&mut result, media_refusals(), LauncherError::media);
        extend(&mut result, sections_refusals(), LauncherError::sections);
        extend(&mut result, payload_refusals(), LauncherError::payload);
        extend(&mut result, release_failures(), LauncherError::release);
        extend(&mut result, session_errors(), LauncherError::session);
        extend(
            &mut result,
            launch_settings_refusals()
                .into_iter()
                .map(|(error, code)| (error, Report::Error(code)))
                .collect(),
            LauncherError::launch_settings,
        );
        extend(
            &mut result,
            folder_refusals()
                .into_iter()
                .map(|(error, code)| (error, Report::Error(code)))
                .collect(),
            LauncherError::folder,
        );
        extend(
            &mut result,
            destination_failures()
                .into_iter()
                .map(|(error, code)| (error, Report::Error(code)))
                .collect(),
            LauncherError::destination,
        );
        extend(
            &mut result,
            launch_errors()
                .into_iter()
                .map(|(error, code)| (error, Report::Error(code)))
                .collect(),
            LauncherError::launch,
        );
        for (error, _) in files_refusals() {
            result.push(finding(LauncherError::files(&error)));
        }
        for (blocker, _) in blockers() {
            result.push(LauncherError::finding(&blocker));
        }
        for (warning, _) in warnings() {
            result.push(LauncherError::warning(&warning));
        }
        for (refusal, _) in DUMP_REFUSALS {
            result.push(finding(LauncherError::dump_refusal(refusal, None)));
            result.push(finding(LauncherError::dump_refusal(refusal, Some("rvz"))));
            result.push(finding(LauncherError::identify(
                &gdl_install::expansions::IdentifyError::Refused(refusal),
                crate::view::input::Slot::Gamecube,
            )));
        }
        for found in [
            None,
            Some(Console::GameCube),
            Some(Console::Nintendo64),
            Some(Console::Dreamcast),
        ] {
            result.push(finding(LauncherError::identify(
                &gdl_install::expansions::IdentifyError::WrongSlot { found },
                crate::view::input::Slot::N64,
            )));
        }
        for (error, report) in media_refusals() {
            if let Report::Error(_) = report {
                result.push(finding(LauncherError::identify(
                    &gdl_install::expansions::IdentifyError::Read(error),
                    crate::view::input::Slot::Dreamcast,
                )));
            }
        }
        for error in [
            io::Error::new(io::ErrorKind::InvalidInput, "synthetic refused program"),
            io::ErrorKind::NotFound.into(),
            io::Error::new(
                io::ErrorKind::InvalidInput,
                FilesError::Link { path: path() },
            ),
        ] {
            result.push(finding(LauncherError::installed_launcher(&error)));
        }
        for given in [0.0, -1.0, 1.1, f64::NAN, f64::INFINITY, f64::NEG_INFINITY] {
            result.push(finding(LauncherError::session(&SessionError::TextSize {
                given,
            })));
        }
        for waiting in [Hold::GameRunning, Hold::LockBusy] {
            result.push(finding(LauncherError::hold(waiting)));
        }
        let unexpected = GameExit {
            code: Some(3),
            signal: None,
            duration: Duration::from_secs(1),
            unexpected: true,
            tail: Vec::new(),
        };
        result.push(finding(
            crate::view::game::GameExitView::from(&unexpected)
                .error
                .unwrap(),
        ));

        // Folder routing can choose a different rule from the operation that supplied its facts.
        for state in [FolderState::Unreadable, FolderState::Pending] {
            let mut inspection = crate::view::tests::inspection();
            inspection.state = state;
            inspection.installation.as_mut().unwrap().access = gdl_install::Access::Writable;
            let folder = crate::mode::folder_view(
                &inspection,
                &crate::mode::FolderFacts::default(),
                crate::view::input::Purpose::Installation,
            );
            result.push(finding(folder.problem.unwrap()));
        }
        // Both integer ranges reach the same size argument; declarations must not narrow it.
        result.push(LauncherError::finding(&Blocker::Space {
            needed: u64::MAX,
            available: 0,
        }));
        assert!(result.iter().any(|case| {
            case.args
                .values()
                .any(|value| matches!(value, ArgValue::Unsigned(_)))
        }));
        result
    }

    /// Every notice builder, including absent optional probe fields and destination warnings.
    pub(crate) fn notice_cases() -> Vec<crate::job::Notice> {
        use crate::job::{Notice, NoticeSource};
        let mut cases: Vec<_> = notices()
            .into_iter()
            .map(|(notice, _)| Notice::from(&notice))
            .collect();
        cases.extend(
            update_notices()
                .into_iter()
                .map(|(notice, _)| Notice::from(&notice)),
        );
        cases.extend(
            expansion_notices()
                .into_iter()
                .map(|(notice, _)| Notice::from(&notice)),
        );
        cases.extend(warnings().into_iter().map(|(warning, _)| {
            let finding = LauncherError::warning(&warning);
            Notice {
                source: NoticeSource::Folder,
                rule: finding.rule,
                code: finding.code,
                args: finding.args,
                detail: None,
            }
        }));
        cases
    }

    #[test]
    fn every_code_and_rule_declares_its_arguments() {
        use super::{ARGUMENT_SCHEMAS, NOTICE_ARGUMENT_SCHEMAS, arg_types, common_arg_types};
        let mut rules = BTreeSet::new();
        for schema in ARGUMENT_SCHEMAS {
            assert!(CODES.contains(&schema.code), "{}", schema.code);
            assert!(
                rules.insert((schema.code, schema.rule)),
                "duplicate {} {}",
                schema.code,
                schema.rule
            );
            let names: BTreeSet<_> = schema.args.iter().map(|(name, _)| *name).collect();
            assert_eq!(
                names.len(),
                schema.args.len(),
                "{} {}",
                schema.code,
                schema.rule
            );
            assert_eq!(arg_types(schema.code, schema.rule), schema.args);
        }
        let mut notices = BTreeSet::new();
        for schema in NOTICE_ARGUMENT_SCHEMAS {
            assert!(CODES.contains(&schema.code), "{}", schema.code);
            assert!(
                notices.insert(schema.rule),
                "duplicate notice {}",
                schema.rule
            );
            let names: BTreeSet<_> = schema.args.iter().map(|(name, _)| *name).collect();
            assert_eq!(names.len(), schema.args.len(), "{}", schema.rule);
            assert_eq!(super::notice_arg_types(schema.rule), schema.args);
        }
        let cases = argument_cases();
        for code in CODES {
            let mut matching = cases.iter().filter(|case| case.code == code);
            let Some(first) = matching.next() else {
                assert!(common_arg_types(code).is_empty(), "{code}");
                continue;
            };
            let mut common: BTreeSet<_> = first.args.keys().copied().collect();
            for case in matching {
                common.retain(|name| case.args.contains_key(name));
            }
            let declared: BTreeSet<_> = common_arg_types(code)
                .iter()
                .map(|(name, _)| *name)
                .collect();
            assert_eq!(common, declared, "common arguments for {code}");
            for case in cases.iter().filter(|case| case.code == code) {
                for argument in common_arg_types(code) {
                    assert!(
                        arg_types(case.code, case.rule).contains(argument),
                        "shared argument {argument:?} differs for {} {}",
                        case.code,
                        case.rule
                    );
                }
            }
        }
    }

    /// A launcher file of this system's kind carrying `runtime`, written into `dir` outside the
    /// installation, signed on Windows as a release is, with its sections found as the launcher
    /// finds its own.
    fn bundled(dir: &Path, runtime: &RuntimeFiles) -> Sections<File> {
        let mut file = if cfg!(windows) { tiny_pe() } else { tiny_elf() };
        append_sections(&mut file, &[(RUNTIME_SECTION, &runtime.zip())], 0);
        #[cfg(windows)]
        fake_sign(&mut file);
        let path = dir.join("launcher");
        std::fs::write(&path, file).unwrap();
        Sections::of_path(&path)
            .expect("the tests' launcher file keeps the sections' rules")
            .expect("the tests' launcher file carries sections")
    }

    /// An installation of the standard runtime of `version` for the system the tests run on, in
    /// `dir`, as the launcher leaves one.
    fn installation(dir: &Path, version: &str) -> InstallFixture {
        let platform =
            Platform::of_this_build().expect("a release is built for the system the tests run on");
        let runtime = RuntimeFiles::standard(platform.as_str(), version);
        InstallFixture::write(&dir.join("game"), runtime).unwrap()
    }

    /// What updating the installation `fixture` from the launcher file carrying `runtime`, written
    /// into `dir`, by the launcher of version `running` fails with, the job asked to stop before
    /// it begins when `cancelled`.
    #[track_caller]
    fn update_failure(
        dir: &Path,
        fixture: &InstallFixture,
        runtime: &RuntimeFiles,
        running: &str,
        cancelled: bool,
    ) -> UpdateFailure {
        let mut source = bundled(dir, runtime);
        let running = Version::parse(running).unwrap();
        let cancel = Cancel::default();
        if cancelled {
            cancel.cancel();
        }
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let request = UpdateRequest {
            root: &fixture.root,
            running: &running,
            source: UpdateSource::Bundled(&mut source),
        };
        gdl_install::update(request, &job).unwrap_err()
    }

    /// What recovering the jobs left in the folder `root` for the launcher of version `running`
    /// fails with.
    #[track_caller]
    fn recover_failure(root: &Path, running: &str) -> RecoverError {
        let running = Version::parse(running).unwrap();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        gdl_install::recover(root, &running, &mut Unrecorded, &job).unwrap_err()
    }

    /// What checking the tree of `expansion` at `root` against its manifests alone fails with, the
    /// check asked to stop before it begins when `cancelled`.
    #[track_caller]
    fn check_failure(root: &Path, expansion: Expansion, cancelled: bool) -> VerifyError {
        let cancel = Cancel::default();
        if cancelled {
            cancel.cancel();
        }
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        verify_tree(root, expansion, None, &job).unwrap_err()
    }

    /// The state of `expansion` in the folder `root`, for the launcher of [`VERSION`], with the
    /// code of the problem it shows.
    fn shown(root: &Path, expansion: Expansion) -> (ExpansionState, Option<&'static str>) {
        let running = Version::parse(VERSION).unwrap();
        let status = expansions::status(root, expansion, &running);
        (status.state, expansion_state(status.state))
    }

    /// What planning an install or a repair of `expansion` in the folder `root` from the dump at
    /// `dump`, by the launcher of [`VERSION`], fails with.
    #[track_caller]
    fn expansion_plan_failure(root: &Path, expansion: Expansion, dump: &Path) -> ExpansionError {
        let running = Version::parse(VERSION).unwrap();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        expansions::plan(root, expansion, dump, &running, &job).unwrap_err()
    }

    /// What installing `expansion` into the folder `root` from the dump at `dump`, or repairing it
    /// there when `repair`, by the launcher of [`VERSION`], fails with.
    #[track_caller]
    fn expansion_change_failure(
        root: &Path,
        expansion: Expansion,
        dump: &Path,
        repair: bool,
    ) -> ExpansionFailure {
        let running = Version::parse(VERSION).unwrap();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let changed = if repair {
            expansions::repair(root, expansion, dump, &running, &job)
        } else {
            expansions::install(root, expansion, dump, &running, &job)
        };
        changed.unwrap_err()
    }

    /// Holds what a change to an expansion, or its plan, failed with in the case `case` to the
    /// rule `rule` and the code `code`.
    #[track_caller]
    fn assert_expansion_failure(
        case: &str,
        error: &ExpansionError,
        rule: &str,
        code: &'static str,
    ) {
        assert_eq!(error.rule(), rule, "{case}: {error}");
        assert_eq!(expansion(error), Report::Error(code), "{case}: {error}");
    }

    #[test]
    fn every_refusal_maps_to_its_code() {
        for (error, expected) in payload_refusals() {
            assert_eq!(payload(&error), expected, "{}: {error}", error.rule());
        }
        for (error, expected) in sections_refusals() {
            assert_eq!(sections(&error), expected, "{}: {error}", error.rule());
        }
        for (error, expected) in receipt_refusals() {
            assert_eq!(receipt(&error), expected, "{error:?}");
        }
        for (error, expected) in folder_refusals() {
            assert_eq!(folder(&error), expected, "{error:?}");
        }
        for (error, expected) in lock_refusals() {
            assert_eq!(lock(&error), expected, "{error:?}");
        }
        for (error, expected) in game_use_refusals() {
            assert_eq!(game_use(&error), expected, "{error:?}");
        }
        for (error, expected) in game_start_refusals() {
            assert_eq!(game_start(&error), expected, "{}: {error}", error.rule());
        }
        for (folder_state, expected) in STATES {
            assert_eq!(state(folder_state), expected, "{}", folder_state.as_str());
        }
        for (refused, expected) in REFUSALS {
            assert_eq!(refusal(refused), expected, "{refused:?}");
        }
        for (error, expected) in media_refusals() {
            assert_eq!(media(&error), expected, "{}: {error}", error.rule());
        }
        for (refused, expected) in DUMP_REFUSALS {
            assert_eq!(dump_refusal(refused), expected, "{}", refused.as_str());
        }
        for (error, expected) in files_refusals() {
            assert_eq!(files(&error), expected, "{}: {error}", error.rule());
        }
        // A file someone chose to be read reports a link on its path as such; the rest as every
        // file operation does.
        for (error, expected) in files_refusals() {
            let expected = match error {
                FilesError::Link { .. } => "folder.links",
                _ => expected,
            };
            assert_eq!(chosen_file(&error), expected, "{}: {error}", error.rule());
        }
        for (error, expected) in extract_refusals() {
            assert_eq!(extract(&error), expected, "{}: {error}", error.rule());
        }
        for (error, expected) in extraction_refusals() {
            assert_eq!(extraction(&error), expected, "{}: {error}", error.rule());
        }
    }

    #[test]
    fn gamecube_and_tpl_rules_name_their_codes() {
        for (rule, code) in GAMECUBE_RULES {
            let error = MediaError::GameCube {
                rule,
                detail: detail(),
            };
            assert_eq!(media(&error), Report::Error(code), "{}", rule.as_str());
        }
        for (rule, code) in TPL_RULES {
            let error = MediaError::Tpl {
                rule,
                detail: detail(),
            };
            assert_eq!(media(&error), Report::Error(code), "{}", rule.as_str());
        }
        // What the decoder refuses a disc's icon for, as it decodes one, reports so: an icon that
        // ends before the table its directory names, one cut short in its pixels, and one of an
        // encoding the launcher does not decode.
        let icon = tpl(5, 8, 8);
        let refused_icons = [
            ("a directory alone", icon[..12].to_vec(), "directory"),
            ("cut short", icon[..icon.len() - 1].to_vec(), "pixels"),
            ("another encoding", tpl(9, 8, 8), "format"),
        ];
        for (case, bytes, rule) in refused_icons {
            let error = first_frame(&bytes).unwrap_err();
            assert!(matches!(error, MediaError::Tpl { .. }), "{case}: {error:?}");
            assert_eq!(error.rule(), rule, "{case}: {error}");
            assert_eq!(media(&error), Report::Error("source.damaged"), "{case}");
        }
        first_frame(&icon).unwrap();
        // What the reader refuses a GameCube image for, as it tells the image, reports so: an
        // image cut short, a CISO's map broken, and a PSP's CSO, which begins with the same mark.
        let dir = tempfile::tempdir().unwrap();
        let iso = synthetic_iso();
        let ciso = synthetic_ciso(&iso);
        let mut broken_map = ciso.clone();
        broken_map[9] = 2;
        let mut psp_cso = ciso[..0x8000].to_vec();
        psp_cso[4..8].copy_from_slice(&0x18_u32.to_le_bytes());
        let refused = [
            (
                "cut short",
                ciso[..ciso.len() - 1].to_vec(),
                "source.incomplete",
            ),
            ("a header alone", iso[..0x43F].to_vec(), "source.incomplete"),
            ("a broken map", broken_map, "source.damaged"),
            ("a PSP's CSO", psp_cso, "source.unsupportedContainer"),
        ];
        for (case, bytes, code) in refused {
            let path = dir.path().join("game.iso");
            std::fs::write(&path, bytes).unwrap();
            let error = identify(&path).unwrap_err();
            assert!(
                matches!(error, MediaError::GameCube { .. }),
                "{case}: {error:?}"
            );
            assert_eq!(media(&error), Report::Error(code), "{case}: {error}");
        }
        // A disc the reader reads but whose header is not the US disc's is judged rather than
        // refused, and its verdict reports what its header's rule does, in a CISO too, where a
        // header without the mark is still read.
        let judged: [(usize, &[u8], &str); 6] = [
            (3, b"P", "source.otherRevision"),
            (6, &[1], "source.otherRevision"),
            (7, &[2], "source.otherRevision"),
            (0, b"X", "source.otherGame"),
            (0x200, b"NKIT", "source.unsupportedContainer"),
            (0x1C, &[0; 4], "source.unrecognized"),
        ];
        for (at, bytes, code) in judged {
            let mut changed = iso.clone();
            changed[at..at + bytes.len()].copy_from_slice(bytes);
            let path = dir.path().join("game.ciso");
            std::fs::write(&path, synthetic_ciso(&changed)).unwrap();
            let refusal = match identify(&path).unwrap().verdict {
                Verdict::Refused(refusal) => refusal,
                other => panic!("{at}: {other:?}"),
            };
            assert_eq!(dump_refusal(refusal), code, "{at}");
        }
        // An image opened to install from is judged past its header too, and what its file table
        // is refused for reports so: a table placed where none may lie, a name no tree may hold,
        // a disc without a file the game needs, and a file of the disc's tree cut short.
        let path = dir.path().join("game.iso");
        std::fs::write(&path, &iso).unwrap();
        GameCubeImage::open(&path).unwrap();
        let tabled: [(&str, usize, &[u8], &str); 3] = [
            (
                "a table inside the header",
                0x424,
                &[0, 0, 4, 0x3F],
                "source.damaged",
            ),
            ("a name holding a separator", 0x86D, b"/", "source.damaged"),
            ("the tower's WAD missing", 0x892, b"X", "source.damaged"),
        ];
        for (case, at, bytes, code) in tabled {
            let mut changed = iso.clone();
            changed[at..at + bytes.len()].copy_from_slice(bytes);
            std::fs::write(&path, changed).unwrap();
            let error = GameCubeImage::open(&path).unwrap_err();
            assert!(
                matches!(error, MediaError::GameCube { .. }),
                "{case}: {error:?}"
            );
            assert_eq!(media(&error), Report::Error(code), "{case}: {error}");
        }
        std::fs::write(&path, &iso[..0x2000]).unwrap();
        let error = GameCubeImage::open(&path).unwrap_err();
        assert_eq!(error.rule(), "truncatedFile", "{error}");
        assert_eq!(media(&error), Report::Error("source.incomplete"));
    }

    #[test]
    fn an_extraction_into_a_folder_reports_what_its_parts_do() {
        // A reader's failure, the extraction's and the staging's, and a dump refused for its
        // container, are the extraction's into a folder, so each reports as it does where it is
        // met.
        for (error, _) in media_refusals() {
            let expected = media(&error);
            let error = ExtractionError::Media(error);
            assert_eq!(extraction(&error), expected, "{}: {error}", error.rule());
        }
        for (error, _) in extract_refusals() {
            let expected = extract(&error);
            let error = ExtractionError::Extract(error);
            assert_eq!(extraction(&error), expected, "{}: {error}", error.rule());
        }
        for (error, _) in files_refusals() {
            let expected = Report::Error(files(&error));
            let error = ExtractionError::Files(error);
            assert_eq!(extraction(&error), expected, "{}: {error}", error.rule());
        }
        for (refused, _) in DUMP_REFUSALS {
            let expected = Report::Error(dump_refusal(refused));
            let error = ExtractionError::Refused { refusal: refused };
            assert_eq!(extraction(&error), expected, "{}: {error}", error.rule());
        }
    }

    #[test]
    fn an_extraction_refused_by_a_reader_or_the_staging_reports_what_they_do() {
        // A reader's failure, the staging's refusal and a dump the trust does not name are the
        // extraction's, so each reports as it does where it is met.
        for (error, _) in media_refusals() {
            let expected = media(&error);
            let error = ExtractError::Media(error);
            assert_eq!(extract(&error), expected, "{}: {error}", error.rule());
        }
        for (error, _) in files_refusals() {
            let expected = Report::Error(files(&error));
            let error = ExtractError::Files(error);
            assert_eq!(extract(&error), expected, "{}: {error}", error.rule());
        }
        for (refused, _) in DUMP_REFUSALS {
            let expected = Report::Error(dump_refusal(refused));
            let error = ExtractError::Refused { refusal: refused };
            assert_eq!(extract(&error), expected, "{}: {error}", error.rule());
        }
    }

    #[test]
    fn every_check_failure_has_its_code() {
        for (error, expected) in verify_refusals() {
            assert_eq!(verify(&error), expected, "{}: {error}", error.rule());
        }
        // What checking a tree fails with as it runs reports so, for each expansion: a tree that
        // is not there, one without its manifests, the same tree reached through a link, and a
        // check asked to stop.
        let dir = tempfile::tempdir().unwrap();
        let tree = dir.path().join(EXTRACTED);
        let link = dir.path().join("link");
        for expansion in Expansion::ALL {
            let error = check_failure(&tree, expansion, false);
            assert!(matches!(error, VerifyError::Io { .. }), "{error:?}");
            assert_eq!(verify(&error), FAILED, "{}", expansion.as_str());
        }
        std::fs::create_dir(&tree).unwrap();
        link_folder(&link, &tree).unwrap();
        let checks = [
            (
                "without its manifests",
                &tree,
                "manifest",
                "expansion.damaged",
            ),
            ("through a link", &link, "links", "folder.links"),
        ];
        for expansion in Expansion::ALL {
            let name = expansion.as_str();
            for (case, root, rule, code) in checks {
                let error = check_failure(root, expansion, false);
                assert_eq!(error.rule(), rule, "{name}, {case}: {error}");
                assert_eq!(verify(&error), Report::Error(code), "{name}, {case}");
            }
            let error = check_failure(&tree, expansion, true);
            assert!(matches!(error, VerifyError::Cancelled), "{name}: {error:?}");
            assert_eq!(verify(&error), Report::Cancelled, "{name}");
        }
    }

    #[test]
    fn every_expansion_state_has_its_code() {
        let listed = EXPANSION_STATES.map(|(listed, _)| listed);
        assert_eq!(listed, ExpansionState::ALL, "every state, each once");
        for (listed, expected) in EXPANSION_STATES {
            assert_eq!(expansion_state(listed), expected, "{}", listed.as_str());
        }
        // What an expansion's status finds reports so, for each expansion: a folder that holds no
        // installation, an installation newer than the launcher, an installation without the
        // expansion, a tree the launcher did not write, both trees, and a receipt that cannot be
        // read standing without a tree.
        let dir = tempfile::tempdir().unwrap();
        let empty = dir.path().join("empty");
        std::fs::create_dir(&empty).unwrap();
        let newer = installation(&dir.path().join("newer"), NEXT);
        for expansion in Expansion::ALL {
            let name = expansion.as_str();
            let unavailable = (ExpansionState::Unavailable, Some("expansion.baseMissing"));
            assert_eq!(shown(&empty, expansion), unavailable, "{name}");
            let newer_state = (ExpansionState::Newer, Some("state.newerLauncher"));
            assert_eq!(shown(&newer.root, expansion), newer_state, "{name}");
            let fixture = installation(&dir.path().join(name), VERSION);
            let root = &fixture.root;
            assert_eq!(
                shown(root, expansion),
                (ExpansionState::Absent, None),
                "{name}"
            );
            let folder = root.join(name);
            std::fs::create_dir_all(folder.join(EXTRACTED)).unwrap();
            let foreign = (ExpansionState::Foreign, Some("expansion.foreign"));
            assert_eq!(shown(root, expansion), foreign, "{name}");
            std::fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
            let conflict = (ExpansionState::Conflict, Some("expansion.toggleConflict"));
            assert_eq!(shown(root, expansion), conflict, "{name}");
            for tree in [EXTRACTED, EXTRACTED_OFF] {
                std::fs::remove_dir(folder.join(tree)).unwrap();
            }
            std::fs::write(folder.join(EXPANSION_RECEIPT), b"{").unwrap();
            let damaged = (ExpansionState::Damaged, Some("expansion.damaged"));
            assert_eq!(shown(root, expansion), damaged, "{name}");
        }
    }

    #[test]
    fn every_expansion_failure_has_its_code() {
        for (error, expected) in expansion_failures() {
            assert_eq!(expansion(&error), expected, "{}: {error}", error.rule());
        }
        // What a change to an expansion, or its plan, fails with as it runs reports so, for each
        // expansion and each before anything is changed: a folder that holds no installation, an
        // installation of a later release, a repair where nothing of the expansion stands,
        // something other than a folder at the expansion's folder, an install over a tree the
        // launcher wrote no receipt for, a cartridge's ROM inside that tree, both trees, and a link
        // at the expansion's folder.
        let dir = tempfile::tempdir().unwrap();
        let rom = dir.path().join("legends.z64");
        std::fs::write(&rom, expansion_rom().bytes).unwrap();
        let empty = dir.path().join("empty");
        std::fs::create_dir(&empty).unwrap();
        let elsewhere = dir.path().join("elsewhere");
        std::fs::create_dir(&elsewhere).unwrap();
        let newer = installation(&dir.path().join("newer"), NEXT);
        for each in Expansion::ALL {
            let name = each.as_str();
            let refused = |case: &str, error: &ExpansionError, rule: &str, code: &'static str| {
                assert_expansion_failure(&format!("{name}, {case}"), error, rule, code);
            };
            let error = expansion_plan_failure(&empty, each, &rom);
            refused(
                "no installation",
                &error,
                "baseMissing",
                "expansion.baseMissing",
            );
            let failure = expansion_change_failure(&empty, each, &rom, false);
            refused(
                "no installation",
                &failure.error,
                "baseMissing",
                "expansion.baseMissing",
            );
            assert_eq!(failure.changes, Changes::None, "{name}");
            let error = expansion_plan_failure(&newer.root, each, &rom);
            refused("a later release", &error, "olderLauncher", "launcher.older");
            let fixture = installation(&dir.path().join(name), VERSION);
            let root = &fixture.root;
            let folder = root.join(name);
            let failure = expansion_change_failure(root, each, &rom, true);
            refused(
                "nothing to repair",
                &failure.error,
                "absent",
                "expansion.absent",
            );
            assert_eq!(failure.changes, Changes::None, "{name}");
            std::fs::write(&folder, b"").unwrap();
            let error = expansion_plan_failure(root, each, &rom);
            refused("a file", &error, "foreign", "expansion.foreign");
            std::fs::remove_file(&folder).unwrap();
            let tree = folder.join(EXTRACTED);
            std::fs::create_dir_all(&tree).unwrap();
            let failure = expansion_change_failure(root, each, &rom, false);
            refused(
                "an install over a tree",
                &failure.error,
                "present",
                "folder.collision",
            );
            assert_eq!(failure.changes, Changes::None, "{name}");
            // A replace would put the tree aside, so a ROM in it is the player's own for the N64
            // expansion; the Dreamcast one refuses it first as another console's dump.
            let inside = tree.join("legends.z64");
            std::fs::copy(&rom, &inside).unwrap();
            let error = expansion_plan_failure(root, each, &inside);
            let (rule, code) = match each {
                Expansion::N64 => ("dumpInside", "expansion.playerFilesInside"),
                Expansion::Dreamcast => ("wrongSlot", "source.wrongSlot"),
            };
            refused("a dump in the tree", &error, rule, code);
            std::fs::create_dir(folder.join(EXTRACTED_OFF)).unwrap();
            let error = expansion_plan_failure(root, each, &rom);
            refused("both trees", &error, "conflict", "expansion.toggleConflict");
            std::fs::remove_dir_all(&folder).unwrap();
            link_folder(&folder, &elsewhere).unwrap();
            let error = expansion_plan_failure(root, each, &rom);
            refused("a link", &error, "links", "folder.links");
        }
    }

    #[test]
    fn every_expansion_refusal_has_its_code() {
        let listed = EXPANSION_REFUSALS.map(|(listed, _)| listed);
        assert_eq!(listed, ExpansionRefusal::ALL, "every refusal, each once");
        for (refused, code) in EXPANSION_REFUSALS {
            assert_eq!(expansion_refusal(refused), code, "{}", refused.rule());
            // A change refused while its expansion's interrupted change is left as it stood
            // reports what the reason it was left for does.
            let error = ExpansionError::Left {
                refusal: refused,
                detail: detail(),
            };
            assert_eq!(expansion(&error), Report::Error(code), "{}", refused.rule());
        }
        // A plan beside its expansion's journal that cannot be read reports so, for each
        // expansion, and leaves the journal as it was.
        let dir = tempfile::tempdir().unwrap();
        let rom = dir.path().join("legends.z64");
        std::fs::write(&rom, expansion_rom().bytes).unwrap();
        let fixture = installation(dir.path(), VERSION);
        let journals = fixture.root.join(STATE_DIR).join(JOURNAL_DIR);
        std::fs::create_dir_all(&journals).unwrap();
        let stamp = pretty_json(&json!({ "schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER }));
        for each in Expansion::ALL {
            let name = each.as_str();
            let journal = journals.join(expansions::journal_name(each));
            std::fs::write(&journal, &stamp).unwrap();
            let refused = expansion_plan_failure(&fixture.root, each, &rom);
            let rule = ExpansionRefusal::JournalUnreadable.rule();
            assert_expansion_failure(name, &refused, rule, "journal.unreadable");
            assert_eq!(std::fs::read(&journal).unwrap(), stamp, "{name}");
        }
    }

    #[test]
    fn a_cancelled_probe_reports_cancelled() {
        // A probe asked to stop is no failure of the game's, so it is never shown as one.
        assert_eq!(game_start(&GameStartError::Cancelled), Report::Cancelled);
        assert_eq!(
            game_start(&GameStartError::TimedOut),
            Report::Error("game.probeFailed")
        );
    }

    #[test]
    fn blockers_and_warnings_name_their_codes() {
        for (finding, code) in blockers() {
            assert_eq!(blocker(&finding), code, "{}: {finding}", finding.rule());
        }
        for (finding, code) in warnings() {
            assert_eq!(warning(&finding), code, "{}: {finding}", finding.rule());
        }
        // What judging a folder refuses an install for reports so: a path that holds an alpha
        // installer's name, a folder that holds an alpha installation, a file, a path through a
        // link, a folder inside an installation, one that holds a name the install would make,
        // and a volume with less room than the install needs.
        let dir = tempfile::tempdir().unwrap();
        let top = dir.path();
        let alpha = top.join("alpha");
        std::fs::create_dir(&alpha).unwrap();
        make_alpha_markers(&alpha, &[ALPHA_NAMES[0]]).unwrap();
        let file = top.join("file.txt");
        std::fs::write(&file, b"kept").unwrap();
        let real = top.join("real");
        std::fs::create_dir(&real).unwrap();
        let link = top.join("link");
        link_folder(&link, &real).unwrap();
        let installation = top.join("installation");
        std::fs::create_dir_all(installation.join(STATE_DIR)).unwrap();
        let taken = top.join("taken");
        std::fs::create_dir_all(taken.join("DATA")).unwrap();
        let names = [RelPath::parse("data", &PAYLOAD_NAMES).unwrap()];
        let judged = [
            (
                "an alpha installer's name",
                top.join(ALPHA_NAMES[2]).join("game"),
                0,
                "folder.otherInstaller",
            ),
            ("an alpha installation", alpha, 0, "folder.otherInstaller"),
            ("a file", file, 0, "folder.notDirectory"),
            ("a link", link.join("game"), 0, "folder.links"),
            (
                "inside an installation",
                installation.join("game"),
                0,
                "folder.insideInstallation",
            ),
            ("a name the install makes", taken, 0, "folder.collision"),
            (
                "too little room",
                top.join("fresh"),
                MORE_THAN_ANY_VOLUME,
                "space.insufficient",
            ),
        ];
        for (case, chosen, needed, code) in judged {
            assert_eq!(blocker_codes(&chosen, &names, needed), [code], "{case}");
        }
        // On Windows, a path longer than the game reaches files below.
        #[cfg(windows)]
        {
            let long = long_root(&top.join("long"), MAX_INSTALL_ROOT_UTF16 + 1).unwrap();
            assert_eq!(blocker_codes(&long, &names, 0), ["path.tooLong"]);
        }
    }

    #[test]
    fn destination_failures_name_their_codes() {
        for (error, code) in destination_failures() {
            assert_eq!(destination(&error), code, "{}: {error}", error.rule());
        }
        // A destination that cannot even be made absolute, such as no path at all, could not be
        // looked at.
        let error = judge_destination(Path::new(""), &[], 0).unwrap_err();
        assert!(matches!(error, DestinationError::Io { .. }), "{error:?}");
        assert_eq!(destination(&error), "io.failed", "{error}");
    }

    #[test]
    fn install_failures_name_their_codes() {
        for (error, expected) in install_failures() {
            assert_eq!(install(&error), expected, "{}: {error}", error.rule());
        }
        // A link is told by where it is: one on the folder chosen, or on a folder above it, the
        // install refuses as the judging does, while one among what the install made, in its
        // staging, was put there by something else.
        let chosen = InstallError::Blocked(Blocker::Links { path: path() });
        assert_eq!(install(&chosen), Report::Error("folder.links"));
        let staged = path().join(STATE_DIR).join(staging_name()).join("Gauntlet");
        let inside = InstallError::Files(FilesError::Link { path: staged });
        assert_eq!(install(&inside), FAILED);
        // A write that found the disk full is told as one wherever the install made it: a file of
        // its own, the runtime's, the launcher's copy, the disc's or the executable the disc's
        // icon is set into.
        let full = || io::Error::from(io::ErrorKind::StorageFull);
        let writes = [
            InstallError::Io {
                path: path(),
                source: full(),
            },
            InstallError::Files(FilesError::Io {
                path: path(),
                source: full(),
            }),
            InstallError::Runtime(PayloadError::Io(full())),
            InstallError::Launcher(SectionsError::Write(full())),
            InstallError::Image(MediaError::Write {
                file: disc_file(),
                source: full(),
            }),
            InstallError::Icon(IconError::Embed {
                path: path(),
                source: full(),
            }),
            InstallError::Icon(IconError::Rehash {
                path: path(),
                source: full(),
            }),
        ];
        for error in writes {
            let expected = Report::Error("space.ranOut");
            assert_eq!(install(&error), expected, "{}: {error}", error.rule());
        }
        // What an install into a folder a link leads to, and one asked to stop, fail with as they
        // run reports so, before either makes anything.
        let source = tempfile::tempdir().unwrap();
        let dir = tempfile::tempdir().unwrap();
        let top = dir.path();
        let real = top.join("real");
        std::fs::create_dir(&real).unwrap();
        let link = top.join("link");
        link_folder(&link, &real).unwrap();
        let failure = install_failure(source.path(), &link.join("game"), false);
        assert!(
            matches!(failure.error, InstallError::Blocked(Blocker::Links { .. })),
            "{failure:?}"
        );
        assert_eq!(install(&failure.error), Report::Error("folder.links"));
        assert_eq!(failure.changes, Changes::None);
        let fresh = top.join("fresh");
        let failure = install_failure(source.path(), &fresh.join("game"), true);
        assert!(
            matches!(failure.error, InstallError::Cancelled),
            "{failure:?}"
        );
        assert_eq!(install(&failure.error), Report::Cancelled);
        assert_eq!(failure.changes, Changes::None);
        assert!(!fresh.exists());
    }

    #[test]
    fn install_fingerprint_refusals_report_dump_hash_mismatch_with_the_path() {
        // A disc whose files the fingerprints do not hold, by a name or by the bytes of a file, is
        // a dump the launcher does not take: the file's path, or the path digest of a file the
        // disc lacks, goes with it, and the player is offered another dump, whether the plan or
        // the copy found it.
        let named = "Gauntlet/PDATA/WAR.WAD";
        for rule in FINGERPRINT_RULES {
            let error = InstallError::Fingerprint {
                path: named.into(),
                rule,
            };
            assert_eq!(install(&error), Report::Error("dump.hashMismatch"));
            let planned = LauncherError::install_plan(&error);
            assert_eq!(
                (planned.code, planned.rule),
                ("dump.hashMismatch", rule.as_str())
            );
            assert_eq!(
                serde_json::to_value(&planned.args).unwrap(),
                json!({"path": named})
            );
            assert_eq!(planned.actions, [Action::ChooseSource]);
            assert_eq!(planned.detail, format!("{named}: {}", rule.as_str()));
            assert_eq!(planned.changes, None);
        }

        // The icon disc with one byte of its war's WAD changed, installed: the copy refuses the
        // file and takes back what the install made, and the problem says so.
        let source = tempfile::tempdir().unwrap();
        let dir = tempfile::tempdir().unwrap();
        let destination = dir.path().join("game");
        let mut disc = icon_iso();
        assert_eq!(disc[gdl_fixtures::WAR_WAD_AT], b'A');
        disc[gdl_fixtures::WAR_WAD_AT] = b'B';
        let path = source.path().join("game.iso");
        std::fs::write(&path, &disc).unwrap();
        let mut image = GameCubeImage::open(&path).unwrap();
        let mut launcher = launcher();
        let trust = DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap();
        let plan = plan_install(&mut image, &mut launcher, &destination, VERSION, &trust).unwrap();
        assert!(plan.is_ready(), "{:?}", plan.blockers);
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let failure =
            install_game(&plan, &mut image, &mut launcher, &mut Unrecorded, &job).unwrap_err();
        assert_eq!(failure.changes, Changes::RolledBack, "{failure:?}");
        assert!(!destination.exists());
        let problem = LauncherError::install(&failure);
        assert_eq!(
            (problem.code, problem.rule),
            ("dump.hashMismatch", "fingerprintDigest")
        );
        assert_eq!(
            serde_json::to_value(&problem.args).unwrap(),
            json!({"path": named})
        );
        assert_eq!(problem.actions, [Action::ChooseSource]);
        assert_eq!(problem.changes, Some(ChangesView::RolledBack));
    }

    #[test]
    fn recovery_failures_name_their_codes() {
        for (error, code) in recovery_failures() {
            let expected = Report::Error(code);
            assert_eq!(recovery(&error), expected, "{}: {error}", error.rule());
        }
        // What recovering a folder fails with reports so: an install's journal whose lock another
        // job holds, one that cannot be read, one a later launcher wrote, and one that says the
        // install is to be taken back beside a receipt that stands.
        let dir = tempfile::tempdir().unwrap();
        let root = dir.path();
        let state = root.join(STATE_DIR);
        let journals = state.join(JOURNAL_DIR);
        std::fs::create_dir_all(&journals).unwrap();
        let journal = journals.join(INSTALL_JOURNAL);
        std::fs::write(&journal, b"{").unwrap();
        let held = InstallFolder::at(root).unwrap().lock().unwrap();
        let error = recovery_failure(root);
        drop(held);
        assert!(
            matches!(error, RecoveryError::Lock(LockError::Busy)),
            "{error:?}"
        );
        assert_eq!(recovery(&error), Report::Error("lock.busy"));
        let error = recovery_failure(root);
        assert!(
            matches!(error, RecoveryError::JournalUnreadable { .. }),
            "{error:?}"
        );
        assert_eq!(recovery(&error), Report::Error("journal.unreadable"));
        let staging = json!({
            "schema": JOURNAL_SCHEMA,
            "minLauncher": MIN_LAUNCHER,
            "phase": "staging",
            "madeFolders": 0,
            "staging": staging_name(),
            "roots": [],
            "published": [],
        });
        let mut later = staging.clone();
        later["minLauncher"] = json!("9.0.0");
        std::fs::write(&journal, pretty_json(&later)).unwrap();
        let error = recovery_failure(root);
        assert!(matches!(error, RecoveryError::NewerLauncher), "{error:?}");
        assert_eq!(recovery(&error), Report::Error("state.newerLauncher"));
        std::fs::write(&journal, pretty_json(&staging)).unwrap();
        std::fs::write(state.join(RECEIPT_FILE), b"{}").unwrap();
        let error = recovery_failure(root);
        assert!(
            matches!(error, RecoveryError::Inconsistent { .. }),
            "{error:?}"
        );
        assert_eq!(recovery(&error), Report::Error("recover.failed"));
        // The same folder reached through a link is refused for the link, as its lock refuses
        // one, before anything in it is looked at.
        let elsewhere = tempfile::tempdir().unwrap();
        let link = elsewhere.path().join("link");
        link_folder(&link, root).unwrap();
        let error = recovery_failure(&link);
        assert!(
            matches!(error, RecoveryError::Lock(LockError::Links { .. })),
            "{error:?}"
        );
        assert_eq!(recovery(&error), Report::Error("folder.links"));
        // A link at the state folder, at its journal folder or at the install's journal, each to a
        // folder that holds what was there, reports as an inspection of the folder reports it. A
        // folder holding the journal stands in for the journal, so that a junction can lead there.
        let running = Version::parse(VERSION).unwrap();
        for at in [STATE_DIR, JOURNAL_DIR, INSTALL_JOURNAL] {
            let dir = tempfile::tempdir().unwrap();
            let root = dir.path().join("game");
            let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
            let moved = dir.path().join("moved");
            // What is at the link's place, and where it is made instead.
            let (link, target, made) = match at {
                STATE_DIR => {
                    let held = moved.join(STATE_DIR);
                    (root.join(STATE_DIR), held.clone(), held.join(JOURNAL_DIR))
                }
                JOURNAL_DIR => {
                    let held = moved.join(JOURNAL_DIR);
                    (journals.clone(), held.clone(), held)
                }
                _ => (journals.join(INSTALL_JOURNAL), moved.clone(), moved),
            };
            std::fs::create_dir_all(&made).unwrap();
            std::fs::write(made.join(INSTALL_JOURNAL), pretty_json(&staging)).unwrap();
            std::fs::create_dir_all(link.parent().unwrap()).unwrap();
            link_folder(&link, &target).unwrap();
            let error = recovery_failure(&root);
            assert!(
                matches!(&error, RecoveryError::Lock(LockError::Links { path }) if *path == link),
                "{at}: {error:?}"
            );
            assert_eq!(recovery(&error), Report::Error("folder.links"), "{at}");
            let inspected = InstallFolder::inspect(&root, &running);
            assert_eq!(super::state(inspected.state), Some("folder.links"), "{at}");
        }
    }

    #[test]
    fn notices_name_their_codes() {
        for (told, code) in notices() {
            assert_eq!(notice(&told), code, "{told:?}");
        }
        for (told, code) in update_notices() {
            assert_eq!(update_notice(&told), code, "{told:?}");
        }
        for (told, code) in expansion_notices() {
            assert_eq!(expansion_notice(&told), code, "{told:?}");
        }
    }

    #[test]
    fn holds_name_the_codes_of_what_they_wait_for() {
        for (held, code) in HOLDS {
            assert_eq!(hold(held), code, "{held:?}");
        }
        // A hold is what a refusal would have been, waited out: the page names both alike.
        assert_eq!(hold(Hold::GameRunning), game_use(&GameUseError::Running));
        assert_eq!(hold(Hold::LockBusy), lock(&LockError::Busy));
    }

    #[test]
    fn every_update_failure_has_its_code() {
        for (error, expected) in update_failures() {
            assert_eq!(update(&error), expected, "{}: {error}", error.rule());
            if let Report::Error(code) = expected {
                let problem = LauncherError::update_plan(&error);
                assert_eq!(problem.code, code, "{error:?}");
                assert_eq!(problem.detail, error.to_string(), "{error:?}");
                assert_eq!(problem.changes, None, "{error:?}");
            }
        }
        // What the update refuses for itself when the recovery it makes first meets it, a lock
        // refused, a look at the game that failed, a later or an older launcher and a cancel
        // during a hold, reports the same code whichever of the two gives it.
        let mut shared: Vec<(UpdateError, RecoverError)> = lock_refusals()
            .into_iter()
            .zip(lock_refusals())
            .map(|((own, _), (met, _))| (UpdateError::Lock(own), RecoverError::Lock(met)))
            .collect();
        shared.extend(
            game_use_refusals()
                .into_iter()
                .zip(game_use_refusals())
                .map(|((own, _), (met, _))| (UpdateError::Game(own), RecoverError::Game(met))),
        );
        shared.extend([
            (UpdateError::NewerLauncher, RecoverError::NewerLauncher),
            (
                UpdateError::OlderLauncher {
                    running: VERSION.into(),
                    installed: NEXT.into(),
                },
                RecoverError::OlderLauncher {
                    running: VERSION.into(),
                    installed: NEXT.into(),
                },
            ),
            (UpdateError::Cancelled, RecoverError::Cancelled),
        ]);
        for (own, met) in shared {
            assert_eq!(update(&own), recover(&met), "{}: {own}", own.rule());
        }
        // What an update fails with as it runs reports so, each before it changes anything: an
        // update by a launcher older than the installation, one that finds an installed file
        // changed, and one asked to stop.
        let dir = tempfile::tempdir().unwrap();
        let newer = installation(&dir.path().join("newer"), NEXT);
        let own = newer.runtime.next(VERSION);
        let failure = update_failure(dir.path(), &newer, &own, VERSION, false);
        assert!(
            matches!(failure.error, UpdateError::OlderLauncher { .. }),
            "{failure:?}"
        );
        assert_eq!(update(&failure.error), Report::Error("launcher.older"));
        assert_eq!(failure.changes, Changes::None);
        let changed = installation(&dir.path().join("changed"), VERSION);
        let config = changed.root.join("data").join("config.json");
        std::fs::write(&config, b"{\"changed\": true}").unwrap();
        let next = changed.runtime.next(NEXT);
        let failure = update_failure(dir.path(), &changed, &next, NEXT, false);
        match &failure.error {
            UpdateError::OwnedFileChanged { name } => assert_eq!(&**name, "data/config.json"),
            other => panic!("{other:?}"),
        }
        assert_eq!(
            update(&failure.error),
            Report::Error("update.ownedFileChanged")
        );
        assert_eq!(failure.changes, Changes::None);
        let stopped = installation(&dir.path().join("stopped"), VERSION);
        let next = stopped.runtime.next(NEXT);
        let failure = update_failure(dir.path(), &stopped, &next, NEXT, true);
        assert!(
            matches!(failure.error, UpdateError::Cancelled),
            "{failure:?}"
        );
        assert_eq!(update(&failure.error), Report::Cancelled);
        assert_eq!(failure.changes, Changes::None);
    }

    #[test]
    fn every_recovery_failure_has_its_code() {
        for (error, expected) in recover_failures() {
            assert_eq!(recover(&error), expected, "{}: {error}", error.rule());
        }
        // What recovering a folder fails with as it runs reports so, each before it changes
        // anything: an update's journal that cannot be read, one a later launcher wrote, and an
        // installation newer than the launcher that recovers it, with a staging an update left.
        let dir = tempfile::tempdir().unwrap();
        let stamp = json!({ "schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER });
        let mut later = stamp.clone();
        later["minLauncher"] = json!("9.0.0");
        let journals: [(&str, Vec<u8>, &str, &str); 2] = [
            (
                UPDATE_JOURNAL,
                b"{".to_vec(),
                "journalUnreadable",
                "journal.unreadable",
            ),
            (
                UPDATE_JOURNAL,
                pretty_json(&later),
                "newerLauncher",
                "state.newerLauncher",
            ),
        ];
        for (case, (name, bytes, rule, code)) in journals.into_iter().enumerate() {
            let root = dir.path().join(case.to_string());
            let journals = root.join(STATE_DIR).join(JOURNAL_DIR);
            std::fs::create_dir_all(&journals).unwrap();
            std::fs::write(journals.join(name), &bytes).unwrap();
            let error = recover_failure(&root, VERSION);
            assert_eq!(error.rule(), rule, "{name}: {error}");
            assert_eq!(recover(&error), Report::Error(code), "{name}: {error}");
            assert_eq!(std::fs::read(journals.join(name)).unwrap(), bytes, "{name}");
        }
        let newer = installation(&dir.path().join("newer"), NEXT);
        let staging = newer
            .root
            .join(STATE_DIR)
            .join(format!("{UPDATE_STAGING_PREFIX}AbC123xy"));
        std::fs::create_dir(&staging).unwrap();
        let error = recover_failure(&newer.root, VERSION);
        assert!(
            matches!(error, RecoverError::OlderLauncher { .. }),
            "{error:?}"
        );
        assert_eq!(recover(&error), Report::Error("launcher.older"));
        assert!(staging.is_dir());
    }

    #[test]
    fn an_expansion_journal_the_recovery_cannot_read_is_its_part() {
        // An expansion's journal of a stamp alone fails no recovery: it is that expansion's part's
        // to report, by the code of why it was left, and stays as it was.
        let dir = tempfile::tempdir().unwrap();
        let stamp = pretty_json(&json!({ "schema": JOURNAL_SCHEMA, "minLauncher": MIN_LAUNCHER }));
        let fixture = installation(dir.path(), VERSION);
        let journals = fixture.root.join(STATE_DIR).join(JOURNAL_DIR);
        std::fs::create_dir_all(&journals).unwrap();
        let name = JOURNAL_NAMES[2];
        std::fs::write(journals.join(name), &stamp).unwrap();
        let running = Version::parse(VERSION).unwrap();
        let cancel = Cancel::default();
        let job = Job {
            cancel: &cancel,
            progress: &NoProgress,
        };
        let recovered =
            gdl_install::recover(&fixture.root, &running, &mut Unrecorded, &job).unwrap();
        match &recovered.n64 {
            ExpansionRecovery::Refused { refusal, detail } => {
                assert_eq!(*refusal, ExpansionRefusal::JournalUnreadable, "{detail}");
                assert_eq!(expansion_refusal(*refusal), "journal.unreadable");
            }
            other => panic!("{other:?}"),
        }
        assert_eq!(recovered.dreamcast, ExpansionRecovery::Nothing);
        assert_eq!(std::fs::read(journals.join(name)).unwrap(), stamp);
    }

    #[test]
    fn every_release_failure_has_its_code() {
        for (error, expected) in release_failures() {
            assert_eq!(release(&error), expected, "{}: {error}", error.rule());
            if let Report::Error(code) = expected {
                let problem = LauncherError::release(&error);
                assert_eq!(problem.code, code, "{error:?}");
                assert_eq!(problem.rule, error.rule(), "{error:?}");
                assert_eq!(problem.detail, error.to_string(), "{error:?}");
                assert_eq!(problem.changes, None, "{error:?}");
            }
        }
        // What reading a checksum list, checking its signature and choosing a request's proxy
        // refuse as they run reports so: a list in no form the release scripts write, a list
        // signed for another release, one signed by no key the keyring holds, and a SOCKS proxy,
        // which no request goes through.
        let version = Version::parse(VERSION).unwrap();
        let list_name = checksums_asset(&version, Platform::WindowsX64);
        let launcher = launcher_asset(&version, Platform::WindowsX64);
        let list = format!("{}  {launcher}\n", "0".repeat(64));
        ChecksumList::parse(list.as_bytes()).unwrap();
        let error = ChecksumList::parse(b"not a digest and a name\n").unwrap_err();
        assert!(
            matches!(error, ReleaseError::ChecksumList { .. }),
            "{error:?}"
        );
        assert_eq!(
            release(&error),
            Report::Error("release.incomplete"),
            "{error}"
        );
        let signed_for = |signed: &str| {
            let comment = format!("timestamp:0\tfile:{list_name}\tversion:{signed}");
            sign_with_test_key(list.as_bytes(), &comment)
        };
        let verify = |keyring: &Keyring, signature: &str| {
            keyring.verify_list(list.as_bytes(), &list_name, &version, signature.as_bytes())
        };
        let key = test_public_key();
        let test_key = Keyring::of(&[key.as_str()]).unwrap();
        verify(&test_key, &signed_for(VERSION)).unwrap();
        let refused = [
            ("another release's", &test_key, signed_for("1.0.0-beta.1")),
            ("by no key it holds", &Keyring::empty(), signed_for(VERSION)),
        ];
        for (case, keyring, signature) in refused {
            let error = verify(keyring, &signature).unwrap_err();
            assert!(
                matches!(error, ReleaseError::Signature { .. }),
                "{case}: {error:?}"
            );
            let expected = Report::Error("release.signatureInvalid");
            assert_eq!(release(&error), expected, "{case}: {error}");
        }
        let socks = ProxySettings::new(
            vec![(
                "https_proxy".to_owned(),
                "socks5://proxy.test:1080".to_owned(),
            )],
            None,
            false,
        );
        let error = socks
            .proxy_for(&"https://api.github.com/".parse().unwrap())
            .unwrap_err();
        assert!(matches!(error, ReleaseError::Proxy { .. }), "{error:?}");
        assert_eq!(release(&error), Report::Error("net.failed"), "{error}");
    }

    #[test]
    fn a_runtime_refused_for_its_sections_reports_what_the_sections_do() {
        // The runtime is read from the launcher file's sections, so a cancel or a failed read
        // there reports as the sections report it, never as a damaged payload.
        for (error, _) in sections_refusals() {
            let expected = sections(&error);
            let error = PayloadError::Sections(error);
            assert_eq!(payload(&error), expected, "{}: {error}", error.rule());
        }
    }

    #[test]
    fn the_code_list_is_exactly_what_the_mappings_return() {
        let listed: BTreeSet<&str> = CODES.into_iter().collect();
        assert_eq!(
            listed.len(),
            CODES.len(),
            "a code is listed twice: {CODES:?}"
        );
        let code_of = |report: Report| match report {
            Report::Error(code) => Some(code),
            Report::Cancelled => None,
        };
        let mut returned = BTreeSet::new();
        returned.extend(
            payload_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(payload(error))),
        );
        returned.extend(
            sections_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(sections(error))),
        );
        returned.extend(receipt_refusals().iter().map(|(error, _)| receipt(error)));
        returned.extend(folder_refusals().iter().map(|(error, _)| folder(error)));
        returned.extend(blockers().iter().map(|(finding, _)| blocker(finding)));
        returned.extend(warnings().iter().map(|(finding, _)| warning(finding)));
        returned.extend(
            destination_failures()
                .iter()
                .map(|(error, _)| destination(error)),
        );
        returned.extend(lock_refusals().iter().map(|(error, _)| lock(error)));
        returned.extend(game_use_refusals().iter().map(|(error, _)| game_use(error)));
        returned.extend(launch_errors().iter().map(|(error, _)| launch(error)));
        returned.extend(game_exit(&GameExit {
            code: Some(3),
            signal: None,
            duration: Duration::from_secs(12),
            unexpected: true,
            tail: Vec::new(),
        }));
        returned.extend(
            session_errors()
                .iter()
                .filter_map(|(error, _)| code_of(session(error))),
        );
        returned.extend(
            start_refusals()
                .iter()
                .map(|(refused, _)| start_refusal(refused)),
        );
        returned.extend(
            game_start_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(game_start(error))),
        );
        returned.extend(
            STATES
                .into_iter()
                .filter_map(|(folder_state, _)| state(folder_state)),
        );
        returned.extend(REFUSALS.into_iter().map(|(refused, _)| refusal(refused)));
        returned.extend(
            media_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(media(error))),
        );
        returned.extend(
            DUMP_REFUSALS
                .into_iter()
                .map(|(refused, _)| dump_refusal(refused)),
        );
        returned.extend(files_refusals().iter().map(|(error, _)| files(error)));
        returned.extend(
            prefs_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(super::prefs(error))),
        );
        returned.extend(
            launch_settings_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(launch_settings(error))),
        );
        returned.extend(files_refusals().iter().map(|(error, _)| chosen_file(error)));
        returned.extend(
            extract_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(extract(error))),
        );
        returned.extend(
            extraction_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(extraction(error))),
        );
        returned.extend(
            verify_refusals()
                .iter()
                .filter_map(|(error, _)| code_of(verify(error))),
        );
        returned.extend(
            EXPANSION_STATES
                .into_iter()
                .filter_map(|(listed, _)| expansion_state(listed)),
        );
        returned.extend(
            install_failures()
                .iter()
                .filter_map(|(error, _)| code_of(install(error))),
        );
        returned.extend(
            recovery_failures()
                .iter()
                .filter_map(|(error, _)| code_of(recovery(error))),
        );
        returned.extend(notices().iter().map(|(told, _)| notice(told)));
        returned.extend(
            release_failures()
                .iter()
                .filter_map(|(error, _)| code_of(release(error))),
        );
        returned.extend(
            recover_failures()
                .iter()
                .filter_map(|(error, _)| code_of(recover(error))),
        );
        returned.extend(
            update_failures()
                .iter()
                .filter_map(|(error, _)| code_of(update(error))),
        );
        returned.extend(update_notices().iter().map(|(told, _)| update_notice(told)));
        returned.extend(
            expansion_failures()
                .iter()
                .filter_map(|(error, _)| code_of(expansion(error))),
        );
        returned.extend(
            EXPANSION_REFUSALS
                .into_iter()
                .map(|(refused, _)| expansion_refusal(refused)),
        );
        returned.extend(
            expansion_notices()
                .iter()
                .map(|(told, _)| expansion_notice(told)),
        );
        returned.extend(HOLDS.into_iter().map(|(held, _)| hold(held)));
        assert_eq!(returned, listed);
    }
}
