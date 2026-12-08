//! Problems shown by the page, with values for its words and actions in primary-first order.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use gdl_extract::{Expansion, ExtractError, VerifyError};
use gdl_files::{FilesError, Hold, MAX_INSTALL_ROOT_UTF16};
use gdl_install::expansions::{ExpansionError, ExpansionFailure, IdentifyError};
use gdl_install::{
    Blocker, Changes, DestinationError, FolderError, GameUseError, IconError, InstallError,
    InstallFailure, LaunchError, LaunchSettingsError, LockError, PayloadError, RecoverError,
    RecoveryError, SectionsError, UpdateError, UpdateFailure, Warning,
};
use gdl_media::{DumpRefusal, MediaError};
use gdl_release::ReleaseError;
use serde::Serialize;

use crate::codes;
use crate::headless::shown;
use crate::prefs::PrefsError;
use crate::startup::DefaultFolderUnavailable;
use crate::view::Finding;
use crate::view::input::Slot;

/// A request the session cannot carry out, or a worker that stopped unexpectedly.
#[derive(Debug, thiserror::Error)]
pub enum SessionError {
    #[error("No stored launcher plan is named {plan}")]
    PlanUnknown { plan: String },
    #[error("A launcher job is already running")]
    JobRunning,
    #[error("No running launcher job is named {job}")]
    JobUnknown { job: String },
    #[error("A launcher job panicked: {detail}")]
    Panicked { detail: Box<str> },
    #[error("The launcher is not running a page check or preview")]
    NotChecking,
    #[error("The launcher cannot carry out this request during a page check or preview")]
    Checking,
    #[error("The folder has no recoverable work: {}", .path.display())]
    NotRecoverable { path: PathBuf },
    #[error("The page supplied a refused path: {given:?}")]
    PathRefused { given: Box<str> },
    #[error("The session did not supply this folder: {}", .path.display())]
    PathNotGiven { path: PathBuf },
    #[error("The folder holds no installation this launcher may change: {}", .path.display())]
    NotChangeable { path: PathBuf },
    #[error("The launcher file carries no runtime")]
    NoRuntime,
    #[error("No forwarded launcher file is available")]
    NotOffered,
    #[error("No newer update source is available")]
    NoUpdate,
    #[error("No release notes are available for {version}")]
    NotesUnavailable { version: String },
    #[error("No game log is available for {}", .folder.display())]
    NoGameLog { folder: PathBuf },
    #[error("The page requested an unknown link: {id:?}")]
    LinkUnknown { id: String },
    #[error("No page check state is named {id:?}")]
    StateUnknown { id: String },
    #[error("The page requested an unsupported text size: {given}")]
    TextSize { given: f64 },
    #[error("The dump is for {}, not {}", .found.map_or("unknown", Slot::as_str), .wanted.as_str())]
    WrongSlot { found: Option<Slot>, wanted: Slot },
    #[error(transparent)]
    Prefs(#[from] PrefsError),
    #[error(transparent)]
    DefaultFolderUnavailable(#[from] DefaultFolderUnavailable),
}

impl SessionError {
    /// The rule that refused the request, kept separate from its diagnostic text.
    pub fn rule(&self) -> &'static str {
        match self {
            Self::PlanUnknown { .. } => "planUnknown",
            Self::JobRunning => "jobRunning",
            Self::JobUnknown { .. } => "jobUnknown",
            Self::Panicked { .. } => "panicked",
            Self::NotChecking => "notChecking",
            Self::Checking => "checking",
            Self::NotRecoverable { .. } => "notRecoverable",
            Self::PathRefused { .. } => "pathRefused",
            Self::PathNotGiven { .. } => "pathNotGiven",
            Self::NotChangeable { .. } => "notChangeable",
            Self::NoRuntime => "noRuntime",
            Self::NotOffered => "notOffered",
            Self::NoUpdate => "noUpdate",
            Self::NotesUnavailable { .. } => "notesUnavailable",
            Self::NoGameLog { .. } => "noGameLog",
            Self::LinkUnknown { .. } => "linkUnknown",
            Self::StateUnknown { .. } => "stateUnknown",
            Self::TextSize { .. } => "textSize",
            Self::WrongSlot { found: None, .. } => "unknownConsole",
            Self::WrongSlot { found: Some(_), .. } => "wrongSlot",
            Self::Prefs(error) => error.rule(),
            Self::DefaultFolderUnavailable(error) => error.rule(),
        }
    }
}

/// A problem's code and rule, its word arguments, what the job left and technical detail.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LauncherError {
    pub code: &'static str,
    pub rule: &'static str,
    pub args: BTreeMap<&'static str, ArgValue>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub changes: Option<ChangesView>,
    pub actions: Vec<Action>,
    pub detail: String,
}

/// A value a code's words take, sent as a plain string or number.
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(untagged)]
pub enum ArgValue {
    Text(String),
    Number(i64),
    /// Byte counts can use the full unsigned range the file system reports.
    Unsigned(u64),
    /// Text-size requests retain fractional values in their diagnostic arguments.
    Decimal(f64),
}

/// How the page sets a wording argument, independently of its plain wire value.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum ArgType {
    Bytes,
    Path,
    Version,
    Count,
    Time,
    Text,
    Names,
    Platform,
    Console,
    Container,
    Expansion,
    KnownFolder,
    Place,
    Tree,
    Verified,
}

impl From<u64> for ArgValue {
    fn from(value: u64) -> Self {
        match i64::try_from(value) {
            Ok(value) => Self::Number(value),
            Err(_) => Self::Unsigned(value),
        }
    }
}

impl LauncherError {
    /// A session failure keeps its complete diagnostic text outside the wording arguments.
    pub fn session(error: &SessionError) -> Self {
        let codes::Report::Error(code) = codes::session(error) else {
            unreachable!("a session failure has a problem code");
        };
        let args = match error {
            SessionError::PlanUnknown { plan } => text_arg("plan", plan),
            SessionError::JobUnknown { job } => {
                BTreeMap::from([("job", ArgValue::Text(job.clone()))])
            }
            SessionError::NotRecoverable { path } | SessionError::PathNotGiven { path } => {
                path_args(path)
            }
            SessionError::PathRefused { given } => text_arg("given", given),
            SessionError::NotesUnavailable { version } => text_arg("version", version),
            SessionError::NoGameLog { folder } => text_arg("folder", &shown(folder)),
            SessionError::LinkUnknown { id } | SessionError::StateUnknown { id } => {
                text_arg("id", id)
            }
            SessionError::TextSize { given } => {
                let value = if given.is_finite() {
                    ArgValue::Decimal(*given)
                } else {
                    // Rust callers can supply values that JSON cannot represent as numbers.
                    ArgValue::Text(given.to_string())
                };
                BTreeMap::from([("given", value)])
            }
            SessionError::WrongSlot { found, wanted } => {
                let mut args = text_arg("wanted", wanted.as_str());
                if let Some(found) = found {
                    args.insert("found", ArgValue::Text(found.as_str().into()));
                }
                args
            }
            SessionError::Prefs(PrefsError::Files(error)) => files_args(error),
            SessionError::JobRunning
            | SessionError::Panicked { .. }
            | SessionError::NotChecking
            | SessionError::Checking
            | SessionError::NotChangeable { .. }
            | SessionError::NoRuntime
            | SessionError::NotOffered
            | SessionError::NoUpdate
            | SessionError::Prefs(PrefsError::Busy)
            | SessionError::DefaultFolderUnavailable(_) => BTreeMap::new(),
        };
        Self {
            code,
            rule: error.rule(),
            args,
            changes: None,
            actions: codes::actions(code, error.rule(), codes::ActionContext::Installation)
                .to_vec(),
            detail: error.to_string(),
        }
    }

    /// Play keeps the receipt's refusal or the system's complete reason for refusing to start.
    pub(crate) fn launch(error: &LaunchError) -> Self {
        if let LaunchError::Receipt(error) = error {
            return Self::receipt(error, codes::ActionContext::Installation);
        }
        let (rule, args) = match error {
            LaunchError::Missing { executable } => {
                ("gameMissing", text_arg("executable", &shown(executable)))
            }
            LaunchError::Start(_) => ("start", BTreeMap::new()),
            LaunchError::Receipt(_) => unreachable!("receipt refusals use their own builder"),
        };
        Self::from_report(
            codes::Report::Error(codes::launch(error)),
            rule,
            args,
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// A refused change of an installation's launch settings keeps the nested refusal's values. No
    /// job of this request waits for another's lock, so a busy lock offers another try, which its
    /// words ask for, rather than a Stop.
    pub(crate) fn launch_settings(error: &LaunchSettingsError) -> Self {
        let args = match error {
            LaunchSettingsError::Receipt(error) => {
                return Self::receipt(error, codes::ActionContext::Installation);
            }
            LaunchSettingsError::Lock(error) => lock_args(error),
            LaunchSettingsError::NewerLauncher { .. } => BTreeMap::new(),
            LaunchSettingsError::Files(error) => files_args(error),
        };
        let mut problem = Self::from_report(
            codes::launch_settings(error),
            error.rule(),
            args,
            error.to_string(),
            codes::ActionContext::Installation,
        );
        if matches!(error, LaunchSettingsError::Lock(LockError::Busy)) {
            problem.actions = vec![Action::Retry];
        }
        problem
    }

    /// A folder refused before Play still keeps the path the library actually inspected.
    pub fn folder(error: &FolderError) -> Self {
        let (rule, path) = match error {
            FolderError::Links { path } => ("links", path),
            FolderError::NotDirectory { path } => ("notDirectory", path),
            FolderError::Absent { path } => ("absent", path),
            FolderError::Io { path, .. } => ("io", path),
        };
        Self::from_report(
            codes::Report::Error(codes::folder(error)),
            rule,
            path_args(path),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// An install's planning refusal carries every value its nested error makes available.
    pub(crate) fn install_plan(error: &InstallError) -> Self {
        Self::from_report(
            codes::install(error),
            error.rule(),
            install_args(error),
            error.to_string(),
            codes::ActionContext::Destination,
        )
    }

    /// A failed install keeps the library's account of what it left in the destination.
    pub(crate) fn install(failure: &InstallFailure) -> Self {
        let mut error = Self::install_plan(&failure.error);
        error.changes = Some(failure.changes.into());
        error
    }

    /// A release refusal preserves the feed's values without treating its detail as words.
    pub(crate) fn release(error: &ReleaseError) -> Self {
        Self::from_report(
            codes::release(error),
            error.rule(),
            release_args(error),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// An update's plan keeps the nested refusal and the actions for an existing installation.
    pub(crate) fn update_plan(error: &UpdateError) -> Self {
        if let UpdateError::Receipt(error) = error {
            return Self::receipt(error, codes::ActionContext::Installation);
        }
        if let UpdateError::Recover(error) = error {
            let mut problem = Self::recover(error);
            problem.changes = None;
            return problem;
        }
        let rule = if matches!(error, UpdateError::Game(GameUseError::NotWritable { .. })) {
            "executableNotWritable"
        } else {
            error.rule()
        };
        Self::from_report(
            codes::update(error),
            rule,
            update_args(error),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// A failed update keeps the library's account of what it changed or left for recovery.
    pub(crate) fn update(failure: &UpdateFailure) -> Self {
        let mut problem = Self::update_plan(&failure.error);
        problem.changes = Some(failure.changes.into());
        problem
    }

    /// An expansion refusal keeps the requested console even when the dump has none.
    pub(crate) fn expansion_plan(error: &ExpansionError, expansion: Expansion) -> Self {
        if let ExpansionError::Recover(error) = error {
            let mut problem = Self::recover(error);
            problem.changes = None;
            return problem;
        }
        let rule = match error {
            ExpansionError::Game(GameUseError::NotWritable { .. }) => "executableNotWritable",
            ExpansionError::WrongSlot { found: None } => "unknownConsole",
            _ => error.rule(),
        };
        Self::from_report(
            codes::expansion(error),
            rule,
            expansion_args(error, expansion),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// A failed expansion change reports exactly what the library left in the installation.
    pub(crate) fn expansion(failure: &ExpansionFailure, expansion: Expansion) -> Self {
        let mut problem = Self::expansion_plan(&failure.error, expansion);
        problem.changes = Some(failure.changes.into());
        problem
    }

    /// A failed recovery keeps the journals it could not finish for another attempt.
    pub(crate) fn recover(error: &RecoverError) -> Self {
        let rule = if matches!(error, RecoverError::Game(GameUseError::NotWritable { .. })) {
            "executableNotWritable"
        } else {
            error.rule()
        };
        let mut problem = Self::from_report(
            codes::recover(error),
            rule,
            recover_args(error),
            error.to_string(),
            codes::ActionContext::Installation,
        );
        problem.changes = Some(ChangesView::Kept);
        problem
    }

    /// A source read's failure preserves its file name without interpreting technical detail.
    pub(crate) fn media(error: &MediaError) -> Self {
        Self::from_report(
            codes::media(error),
            error.rule(),
            media_args(error),
            error.to_string(),
            codes::ActionContext::Destination,
        )
    }

    /// A destination's failed look keeps its own path and the actions for choosing a folder.
    pub(crate) fn destination(error: &DestinationError) -> Self {
        let args = match error {
            DestinationError::Io { path, .. } => path_args(path),
            DestinationError::Files(error) => files_args(error),
        };
        Self::from_report(
            codes::Report::Error(codes::destination(error)),
            error.rule(),
            args,
            error.to_string(),
            codes::ActionContext::Destination,
        )
    }

    /// Reading the runtime's licence entries preserves the archive's exact refusal.
    pub(crate) fn payload(error: &PayloadError) -> Self {
        Self::from_report(
            codes::payload(error),
            error.rule(),
            payload_args(error),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// A read of a chosen path distinguishes a link from a failed ordinary file operation.
    pub fn files(error: &FilesError) -> Self {
        Self::from_report(
            codes::Report::Error(codes::chosen_file(error)),
            error.rule(),
            files_args(error),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// A native window or opener failure keeps its full diagnostic without inventing a path.
    pub fn io(error: &std::io::Error) -> Self {
        Self::from_report(
            codes::Report::Error(codes::io(error)),
            "io",
            BTreeMap::new(),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// The source's refusal retains the container when its wording names one.
    pub(crate) fn dump_refusal(refusal: DumpRefusal, container: Option<&str>) -> Self {
        let args = if refusal == DumpRefusal::UnsupportedContainer {
            container.map_or_else(BTreeMap::new, |container| text_arg("container", container))
        } else {
            BTreeMap::new()
        };
        Self::from_report(
            codes::Report::Error(codes::dump_refusal(refusal)),
            refusal.as_str(),
            args,
            IdentifyError::Refused(refusal).to_string(),
            codes::ActionContext::Destination,
        )
    }

    /// Identification names the requested console as well as the one the dump contains.
    pub(crate) fn identify(error: &IdentifyError, wanted: Slot) -> Self {
        let mut problem = match error {
            IdentifyError::Read(error) => Self::media(error),
            IdentifyError::Refused(refusal) => Self::dump_refusal(*refusal, None),
            IdentifyError::WrongSlot { found } => Self::session(&SessionError::WrongSlot {
                found: found.map(Slot::from),
                wanted,
            }),
        };
        problem.detail = error.to_string();
        problem
    }

    /// Starting a copy preserves the link check's structured evidence and a vanished copy.
    pub(crate) fn installed_launcher(error: &std::io::Error) -> Self {
        if let Some(files) = error
            .get_ref()
            .and_then(|source| source.downcast_ref::<FilesError>())
        {
            let mut problem = Self::files(files);
            problem.detail = error.to_string();
            return problem;
        }
        if error.kind() == std::io::ErrorKind::NotFound {
            let mut problem = Self::session(&SessionError::NotOffered);
            problem.detail = error.to_string();
            return problem;
        }
        Self::from_report(
            codes::Report::Error(codes::installed_launcher(error)),
            "io",
            BTreeMap::new(),
            error.to_string(),
            codes::ActionContext::Installation,
        )
    }

    /// A launcher file rejected before planning keeps the section reader's exact refusal.
    pub(crate) fn sections(error: &SectionsError) -> Self {
        Self::from_report(
            codes::sections(error),
            error.rule(),
            sections_args(error),
            error.to_string(),
            codes::ActionContext::Destination,
        )
    }

    /// Cancellation is a job outcome; callers build a problem only for an actual refusal.
    fn from_report(
        report: codes::Report,
        rule: &'static str,
        args: BTreeMap<&'static str, ArgValue>,
        detail: String,
        context: codes::ActionContext,
    ) -> Self {
        let codes::Report::Error(code) = report else {
            unreachable!("a cancelled operation has no problem");
        };
        Self {
            code,
            rule,
            args,
            changes: None,
            actions: codes::actions(code, rule, context).to_vec(),
            detail,
        }
    }

    /// A hold offers Stop while the worker keeps waiting for the condition to end.
    pub(crate) fn hold(hold: Hold) -> Self {
        let (rule, detail) = match hold {
            Hold::GameRunning => (
                GameUseError::Running.rule(),
                GameUseError::Running.to_string(),
            ),
            Hold::LockBusy => (LockError::Busy.rule(), LockError::Busy.to_string()),
        };
        let code = codes::hold(hold);
        Self {
            code,
            rule,
            args: BTreeMap::new(),
            changes: None,
            actions: codes::actions(code, rule, codes::ActionContext::Installation).to_vec(),
            detail,
        }
    }

    /// The values of a destination refusal, apart from its technical text.
    pub(crate) fn finding(blocker: &Blocker) -> Finding {
        let args = match blocker {
            Blocker::Unsupported { native_machine } => BTreeMap::from([(
                "nativeMachine",
                ArgValue::Number(i64::from(*native_machine)),
            )]),
            Blocker::ReservedName { name } => {
                BTreeMap::from([("name", ArgValue::Text((*name).into()))])
            }
            Blocker::Unreachable { path }
            | Blocker::NotDirectory { path }
            | Blocker::Links { path }
            | Blocker::InsideInstallation { path }
            | Blocker::NotWritable { path }
            | Blocker::IgnoresCase { path }
            | Blocker::Noexec { path } => BTreeMap::from([("path", ArgValue::Text(shown(path)))]),
            Blocker::OtherInstaller { markers } => {
                BTreeMap::from([("markers", ArgValue::Text(markers.join(", ")))])
            }
            Blocker::Collision { names } => {
                BTreeMap::from([("names", ArgValue::Text(names.join(", ")))])
            }
            Blocker::TooLong { units } => BTreeMap::from([
                (
                    "units",
                    ArgValue::from(u64::try_from(*units).expect("path length fits u64")),
                ),
                (
                    "limit",
                    ArgValue::from(
                        u64::try_from(MAX_INSTALL_ROOT_UTF16).expect("path limit fits u64"),
                    ),
                ),
            ]),
            Blocker::Space { needed, available } => BTreeMap::from([
                ("needed", ArgValue::from(*needed)),
                ("available", ArgValue::from(*available)),
            ]),
        };
        Finding {
            code: codes::blocker(blocker),
            rule: blocker.rule(),
            args,
        }
    }

    /// A destination warning keeps its rule and values separate from failure actions.
    pub(crate) fn warning(warning: &Warning) -> Finding {
        let args = match warning {
            Warning::CloudSynced { path } => {
                BTreeMap::from([("path", ArgValue::Text(shown(path)))])
            }
            Warning::Protected { folder, path } => BTreeMap::from([
                ("folder", ArgValue::Text(folder.as_str().into())),
                ("path", ArgValue::Text(shown(path))),
            ]),
            Warning::NonAsciiOldWindows { build } => {
                BTreeMap::from([("build", ArgValue::Number(i64::from(*build)))])
            }
            Warning::LegendsCopy { expansion, levels } => BTreeMap::from([
                ("expansion", ArgValue::Text(expansion.as_str().into())),
                ("levels", ArgValue::Text(shown(levels))),
            ]),
        };
        Finding {
            code: codes::warning(warning),
            rule: warning.rule(),
            args,
        }
    }
}

/// What a job left in its folder; only a successful result uses `Committed`.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum ChangesView {
    None,
    RolledBack,
    Kept,
    Committed,
}

impl From<Changes> for ChangesView {
    fn from(changes: Changes) -> Self {
        match changes {
            Changes::None => Self::None,
            Changes::RolledBack => Self::RolledBack,
            Changes::Kept => Self::Kept,
        }
    }
}

fn text_arg(name: &'static str, text: &str) -> BTreeMap<&'static str, ArgValue> {
    BTreeMap::from([(name, ArgValue::Text(text.into()))])
}

fn path_args(path: &Path) -> BTreeMap<&'static str, ArgValue> {
    text_arg("path", &shown(path))
}

fn files_args(error: &FilesError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        FilesError::Io { path, .. }
        | FilesError::Link { path }
        | FilesError::Json { path, .. }
        | FilesError::Exists { path } => path_args(path),
        FilesError::TooLarge { path, limit } => {
            let mut args = path_args(path);
            args.insert("limit", ArgValue::from(*limit));
            args
        }
        FilesError::NotRoot { name } => text_arg("name", name),
    }
}

fn media_args(error: &MediaError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        MediaError::Io { path, .. } => path_args(path),
        MediaError::Write { file, .. } => text_arg("file", file.as_str()),
        MediaError::Cancelled
        | MediaError::Rom { .. }
        | MediaError::Disc { .. }
        | MediaError::GameCube { .. }
        | MediaError::Tpl { .. } => BTreeMap::new(),
    }
}

fn sections_args(error: &SectionsError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        SectionsError::TableLength { len } => BTreeMap::from([("len", ArgValue::from(*len))]),
        SectionsError::Schema { found } => BTreeMap::from([("found", ArgValue::from(*found))]),
        SectionsError::ProgramLength { recorded, actual } => BTreeMap::from([
            ("recorded", ArgValue::from(*recorded)),
            ("actual", ArgValue::from(*actual)),
        ]),
        SectionsError::SectionName { name }
        | SectionsError::SectionDigestText { name }
        | SectionsError::SectionTooLarge { name }
        | SectionsError::SectionDigest { name }
        | SectionsError::MissingSection { name } => text_arg("name", name),
        SectionsError::SectionPlace {
            name, offset, size, ..
        } => BTreeMap::from([
            ("name", ArgValue::Text(name.to_string())),
            ("offset", ArgValue::from(*offset)),
            ("size", ArgValue::from(*size)),
        ]),
        SectionsError::Io(_)
        | SectionsError::Write(_)
        | SectionsError::UnknownProgram
        | SectionsError::PeHeaders { .. }
        | SectionsError::ElfHeaders { .. }
        | SectionsError::CertificatesUnaligned
        | SectionsError::CertificatesNotAtEnd
        | SectionsError::CertificatesInsideImage
        | SectionsError::TableHash
        | SectionsError::TableJson { .. }
        | SectionsError::TableNotAfterSections
        | SectionsError::NoSections
        | SectionsError::Cancelled => BTreeMap::new(),
    }
}

fn payload_args(error: &PayloadError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        PayloadError::TooManyEntries { count } => BTreeMap::from([(
            "count",
            ArgValue::from(u64::try_from(*count).expect("entry count fits u64")),
        )]),
        PayloadError::TooLarge { bytes } | PayloadError::BuildInfoTooLarge { bytes } => {
            BTreeMap::from([("bytes", ArgValue::from(*bytes))])
        }
        PayloadError::Encrypted { name }
        | PayloadError::DataDescriptor { name }
        | PayloadError::Directory { name }
        | PayloadError::Link { name }
        | PayloadError::Duplicate { name }
        | PayloadError::Conflict { name }
        | PayloadError::UnknownRoot { name }
        | PayloadError::FileAsFolder { name }
        | PayloadError::FolderAsFile { name }
        | PayloadError::PlatformRoot { name }
        | PayloadError::DataNotJson { name }
        | PayloadError::Missing { name }
        | PayloadError::Executable { name }
        | PayloadError::Digest { name }
        | PayloadError::Inventory { name }
        | PayloadError::Damaged { name, .. } => text_arg("name", name),
        PayloadError::Method { name, method } => BTreeMap::from([
            ("name", ArgValue::Text(name.to_string())),
            ("method", ArgValue::Number(i64::from(*method))),
        ]),
        PayloadError::Name { error } => text_arg("name", &error.name),
        PayloadError::Version { text } | PayloadError::Platform { text } => text_arg("text", text),
        PayloadError::OtherPlatform { platform } => text_arg("platform", platform.as_str()),
        PayloadError::OtherVersion { found, expected } => BTreeMap::from([
            ("found", ArgValue::Text(found.to_string())),
            ("expected", ArgValue::Text(expected.to_string())),
        ]),
        PayloadError::Sections(error) => sections_args(error),
        PayloadError::Archive
        | PayloadError::Zip64
        | PayloadError::Rows { .. }
        | PayloadError::LocalHeader { .. }
        | PayloadError::BuildInfo { .. }
        | PayloadError::VersionFile
        | PayloadError::Cancelled
        | PayloadError::Io(_) => BTreeMap::new(),
    }
}

fn lock_args(error: &LockError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        LockError::Busy => BTreeMap::new(),
        LockError::Links { path }
        | LockError::NoStateFolder { path }
        | LockError::Io { path, .. } => path_args(path),
    }
}

fn install_args(error: &InstallError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        InstallError::Blocked(blocker) => LauncherError::finding(blocker).args,
        InstallError::Destination(DestinationError::Io { path, .. })
        | InstallError::Icon(IconError::Embed { path, .. } | IconError::Rehash { path, .. })
        | InstallError::Io { path, .. } => path_args(path),
        InstallError::Destination(DestinationError::Files(error)) | InstallError::Files(error) => {
            files_args(error)
        }
        InstallError::Image(error) | InstallError::Icon(IconError::Tpl(error)) => media_args(error),
        InstallError::Fingerprint { path, .. } => text_arg("path", path),
        InstallError::Runtime(error) => payload_args(error),
        InstallError::Launcher(error) => sections_args(error),
        InstallError::Lock(error) => lock_args(error),
        InstallError::Icon(IconError::Decoded)
        | InstallError::Record { .. }
        | InstallError::Cancelled => BTreeMap::new(),
    }
}

fn release_args(error: &ReleaseError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        ReleaseError::Status { status, url } => BTreeMap::from([
            ("status", ArgValue::Number(i64::from(*status))),
            ("url", ArgValue::Text(url.to_string())),
        ]),
        ReleaseError::RateLimited { reset_at } => {
            let until = reset_at.unwrap_or_else(|| {
                std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map_or(0, |elapsed| elapsed.as_secs())
                    .saturating_add(gdl_release::SECONDARY_LIMIT_WAIT)
            });
            let mut args = text_arg("until", &crate::updating::time_text(until));
            if let Some(reset_at) = reset_at {
                args.insert("resetAt", ArgValue::from(*reset_at));
            }
            args
        }
        ReleaseError::UntrustedHost { url } | ReleaseError::Redirects { url } => {
            text_arg("url", url)
        }
        ReleaseError::AssetList { tag } => text_arg("tag", tag),
        ReleaseError::Incomplete { asset }
        | ReleaseError::Ambiguous { asset }
        | ReleaseError::Oversize { asset }
        | ReleaseError::Corrupt { asset }
        | ReleaseError::ChecksumMismatch { asset } => text_arg("asset", asset),
        ReleaseError::Io { path, .. } => path_args(path),
        ReleaseError::Offline { .. }
        | ReleaseError::Failed { .. }
        | ReleaseError::ResponseTooLarge
        | ReleaseError::InvalidResponse { .. }
        | ReleaseError::TooManyReleases
        | ReleaseError::ChecksumList { .. }
        | ReleaseError::Signature { .. }
        | ReleaseError::Proxy { .. }
        | ReleaseError::Cancelled => BTreeMap::new(),
    }
}

fn update_args(error: &UpdateError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        UpdateError::Lock(error) => lock_args(error),
        UpdateError::Recover(error) => recover_args(error),
        UpdateError::Receipt(error) => {
            LauncherError::receipt(error, codes::ActionContext::Installation).args
        }
        UpdateError::OlderLauncher { running, installed } => BTreeMap::from([
            ("running", ArgValue::Text(running.to_string())),
            ("installed", ArgValue::Text(installed.to_string())),
        ]),
        UpdateError::Source(error) => sections_args(error),
        UpdateError::Runtime(error) => payload_args(error),
        UpdateError::Release(error) => release_args(error),
        UpdateError::InstalledNames { name }
        | UpdateError::Unowned { name }
        | UpdateError::OwnedFileChanged { name }
        | UpdateError::Changed { name } => text_arg("name", name),
        UpdateError::CaseChange { old, new } => BTreeMap::from([
            ("old", ArgValue::Text(old.to_string())),
            ("new", ArgValue::Text(new.to_string())),
        ]),
        UpdateError::Links { path }
        | UpdateError::Game(GameUseError::NotWritable { path } | GameUseError::Io { path, .. })
        | UpdateError::Icon(IconError::Embed { path, .. } | IconError::Rehash { path, .. })
        | UpdateError::Io { path, .. } => path_args(path),
        UpdateError::Space { needed, available } => BTreeMap::from([
            ("needed", ArgValue::from(*needed)),
            ("available", ArgValue::from(*available)),
        ]),
        UpdateError::Icon(IconError::Tpl(error)) => media_args(error),
        UpdateError::JournalTooLarge { limit } => {
            BTreeMap::from([("limit", ArgValue::from(*limit))])
        }
        UpdateError::Files(error) => files_args(error),
        UpdateError::NewerLauncher
        | UpdateError::CleanupPending
        | UpdateError::SourceMismatch { .. }
        | UpdateError::Archive { .. }
        | UpdateError::Game(GameUseError::Running | GameUseError::Missing)
        | UpdateError::ProbeRefused { .. }
        | UpdateError::Icon(IconError::Decoded)
        | UpdateError::Inconsistent { .. }
        | UpdateError::Cancelled => BTreeMap::new(),
    }
}

fn expansion_args(
    error: &ExpansionError,
    expansion: Expansion,
) -> BTreeMap<&'static str, ArgValue> {
    match error {
        ExpansionError::Lock(error) => lock_args(error),
        ExpansionError::Recover(error) => recover_args(error),
        ExpansionError::OlderLauncher { running, installed } => BTreeMap::from([
            ("running", ArgValue::Text(running.to_string())),
            ("installed", ArgValue::Text(installed.to_string())),
        ]),
        ExpansionError::TooLong { units } => BTreeMap::from([
            (
                "units",
                ArgValue::from(u64::try_from(*units).expect("path length fits u64")),
            ),
            (
                "limit",
                ArgValue::from(u64::try_from(MAX_INSTALL_ROOT_UTF16).expect("path limit fits u64")),
            ),
        ]),
        ExpansionError::Game(
            GameUseError::NotWritable { path } | GameUseError::Io { path, .. },
        )
        | ExpansionError::Links { path }
        | ExpansionError::Present { path }
        | ExpansionError::Absent { path }
        | ExpansionError::Foreign { path }
        | ExpansionError::PlayerFilesInside { path, .. }
        | ExpansionError::OtherVolume { path }
        | ExpansionError::InUse { path }
        | ExpansionError::Taken { path }
        | ExpansionError::Io { path, .. } => path_args(path),
        ExpansionError::Dump(error) => media_args(error),
        ExpansionError::WrongSlot { found } => {
            let mut args = text_arg("wanted", expansion.console().as_str());
            if let Some(found) = found {
                args.insert("found", ArgValue::Text(found.as_str().into()));
            }
            args
        }
        ExpansionError::TooManyTracks { tracks } => BTreeMap::from([(
            "tracks",
            ArgValue::from(u64::try_from(*tracks).expect("track count fits u64")),
        )]),
        ExpansionError::Extract(error) => extract_args(error),
        ExpansionError::Verify(error) => verify_args(error),
        ExpansionError::Damaged { damage } => BTreeMap::from([(
            "damage",
            ArgValue::from(u64::try_from(*damage).expect("damage count fits u64")),
        )]),
        ExpansionError::Space { needed, available } => BTreeMap::from([
            ("needed", ArgValue::from(*needed)),
            ("available", ArgValue::from(*available)),
        ]),
        ExpansionError::SpaceForRepair {
            needed,
            available,
            freed,
        } => BTreeMap::from([
            ("needed", ArgValue::from(*needed)),
            ("available", ArgValue::from(*available)),
            ("freed", ArgValue::from(*freed)),
        ]),
        ExpansionError::Files(error) => files_args(error),
        ExpansionError::Game(GameUseError::Running | GameUseError::Missing)
        | ExpansionError::Cancelled
        | ExpansionError::Left { .. }
        | ExpansionError::Base { .. }
        | ExpansionError::NewerLauncher
        | ExpansionError::NewerReceipt
        | ExpansionError::Conflict
        | ExpansionError::ReceiptUnreadable { .. }
        | ExpansionError::Refused { .. }
        | ExpansionError::Inconsistent { .. } => BTreeMap::new(),
    }
}

fn extract_args(error: &ExtractError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        ExtractError::Media(error) => media_args(error),
        ExtractError::Files(error) => files_args(error),
        ExtractError::Io { path, .. } => path_args(path),
        ExtractError::Changed { path } | ExtractError::Fingerprint { path, .. } => {
            text_arg("path", path)
        }
        ExtractError::Tree { .. }
        | ExtractError::Native { .. }
        | ExtractError::Refused { .. }
        | ExtractError::Cancelled => BTreeMap::new(),
    }
}

fn verify_args(error: &VerifyError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        VerifyError::Links { path }
        | VerifyError::Manifest { path, .. }
        | VerifyError::TooLarge { path }
        | VerifyError::Io { path, .. } => path_args(path),
        VerifyError::Cancelled => BTreeMap::new(),
    }
}

fn recover_args(error: &RecoverError) -> BTreeMap<&'static str, ArgValue> {
    match error {
        RecoverError::Lock(error) | RecoverError::Install(RecoveryError::Lock(error)) => {
            lock_args(error)
        }
        RecoverError::Game(GameUseError::NotWritable { path } | GameUseError::Io { path, .. })
        | RecoverError::Install(RecoveryError::Io { path, .. })
        | RecoverError::Io { path, .. } => path_args(path),
        RecoverError::OlderLauncher { running, installed } => BTreeMap::from([
            ("running", ArgValue::Text(running.to_string())),
            ("installed", ArgValue::Text(installed.to_string())),
        ]),
        RecoverError::Install(RecoveryError::Files(error)) | RecoverError::Files(error) => {
            files_args(error)
        }
        RecoverError::Game(GameUseError::Running | GameUseError::Missing)
        | RecoverError::Cancelled
        | RecoverError::NewerLauncher
        | RecoverError::Install(
            RecoveryError::NewerLauncher
            | RecoveryError::JournalUnreadable { .. }
            | RecoveryError::Inconsistent { .. },
        )
        | RecoverError::UpdateJournalUnreadable { .. }
        | RecoverError::UpdateInconsistent { .. } => BTreeMap::new(),
    }
}

/// An action the page may offer, worded by its string table.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub enum Action {
    Retry,
    ChooseFolder,
    UseDefaultFolder,
    UseSuggestedFolder,
    ChooseSource,
    UseInOtherSlot,
    OpenInstalledLauncher,
    OpenReleases,
    OpenLog,
    CopyDetails,
    Play,
    Stop,
    RemoveThenAdd,
    Update,
    Continue,
}

#[cfg(test)]
pub(crate) mod tests {
    use std::collections::BTreeMap;
    use std::io;
    use std::path::PathBuf;

    use gdl_extract::{
        Expansion, ExtractError, FingerprintRule, NativeRule, TreeRule, VerifyError,
    };
    use gdl_files::{DISC_NAMES, FilesError, Hold, RelPath};
    use gdl_install::expansions::{
        ExpansionError, ExpansionFailure, ExpansionRefusal, IdentifyError, PlayerFiles,
    };
    use gdl_install::{
        Blocker, Changes, DestinationError, FolderError, GameUseError, IconError, InstallError,
        InstallFailure, KnownFolder, LaunchError, LaunchSettingsError, LockError, PayloadError,
        ReceiptError, RecoverError, RecoveryError, SectionsError, UpdateError, UpdateFailure,
        Warning,
    };
    use gdl_media::{Console, DumpRefusal, GameCubeRule, MediaError};
    use gdl_release::{Platform, ReleaseError};
    use serde_json::{Value, json};

    use crate::codes;
    use crate::prefs::PrefsError;
    use crate::startup::DefaultFolderUnavailable;
    use crate::view::input::Slot;

    use super::{Action, ArgType, ArgValue, ChangesView, LauncherError, SessionError};

    /// The most bytes a problem may take when returned by value.
    const MOST_ERROR_BYTES: usize = 128;

    fn value_has_type(value: &ArgValue, kind: ArgType) -> bool {
        match (kind, value) {
            (ArgType::Bytes, ArgValue::Number(value)) => *value >= 0,
            (ArgType::Bytes | ArgType::Count, ArgValue::Unsigned(_))
            | (ArgType::Count, ArgValue::Number(_)) => true,
            (ArgType::Count, ArgValue::Decimal(value)) => value.is_finite(),
            (
                ArgType::Path | ArgType::Version | ArgType::Text | ArgType::Names,
                ArgValue::Text(_),
            ) => true,
            (ArgType::Time, ArgValue::Text(value)) => {
                value.len() == "2026-12-01T12:00:00Z".len()
                    && value.ends_with('Z')
                    && value.as_bytes().get(10) == Some(&b'T')
            }
            (ArgType::Platform, ArgValue::Text(value)) => {
                ["windows-x64", "linux-x64"].contains(&value.as_str())
            }
            (ArgType::Console, ArgValue::Text(value)) => {
                ["gamecube", "n64", "dreamcast"].contains(&value.as_str())
            }
            (ArgType::Container, ArgValue::Text(value)) => [
                "n64Rom",
                "cueSheet",
                "gdi",
                "gameCubeIso",
                "gameCubeCiso",
                "rvz",
                "wia",
                "gcz",
                "wbfs",
                "tgc",
                "nfs",
                "zip",
                "sevenZip",
                "chd",
                "cdi",
                "mdsMdf",
                "nrg",
                "cloneCd",
                "plainIso",
                "unknown",
            ]
            .contains(&value.as_str()),
            (ArgType::Expansion, ArgValue::Text(value)) => {
                ["n64", "dreamcast"].contains(&value.as_str())
            }
            (ArgType::KnownFolder, ArgValue::Text(value)) => {
                ["documents", "desktop", "pictures", "videos", "music"].contains(&value.as_str())
            }
            (ArgType::Place, ArgValue::Text(value)) => [
                "gameFolder",
                "installationAssets",
                "installation",
                "above",
                "own",
                "elsewhere",
            ]
            .contains(&value.as_str()),
            (ArgType::Tree, ArgValue::Text(value)) => ["on", "off"].contains(&value.as_str()),
            (ArgType::Verified, ArgValue::Text(value)) => {
                ["cartridge", "fingerprints", "identity", "manifests"].contains(&value.as_str())
            }
            _ => false,
        }
    }

    #[test]
    fn every_argument_built_is_declared_with_its_type() {
        use std::collections::BTreeSet;

        let mut witnessed = BTreeSet::new();
        for case in crate::codes::tests::argument_cases() {
            let declared = codes::arg_types(case.code, case.rule);
            for (name, value) in case.args {
                let kind = declared
                    .iter()
                    .find_map(|(declared_name, kind)| (*declared_name == name).then_some(*kind))
                    .unwrap_or_else(|| {
                        panic!("undeclared argument {} {} {name}", case.code, case.rule)
                    });
                // JSON cannot carry these Rust-only inputs; their diagnostic spelling is kept.
                let nonfinite_size = (case.code, case.rule, name)
                    == ("internal", "textSize", "given")
                    && matches!(&value, ArgValue::Text(text) if ["NaN", "inf", "-inf"].contains(&text.as_str()));
                assert!(
                    value_has_type(&value, kind) || nonfinite_size,
                    "{} {} {name}: {value:?} is not {kind:?}",
                    case.code,
                    case.rule
                );
                witnessed.insert((case.code, case.rule, name, kind));
            }
        }
        let declared: BTreeSet<_> = codes::ARGUMENT_SCHEMAS
            .iter()
            .flat_map(|schema| {
                schema
                    .args
                    .iter()
                    .map(move |(name, kind)| (schema.code, schema.rule, *name, *kind))
            })
            .collect();
        assert_eq!(
            witnessed, declared,
            "every declaration needs a real builder witness"
        );
    }

    #[test]
    fn every_notice_argument_built_is_declared_with_its_type() {
        use std::collections::BTreeSet;

        let mut witnessed = BTreeSet::new();
        for notice in crate::codes::tests::notice_cases() {
            let schema = codes::NOTICE_ARGUMENT_SCHEMAS
                .iter()
                .find(|schema| schema.rule == notice.rule)
                .unwrap_or_else(|| panic!("undeclared notice {}", notice.rule));
            assert_eq!(schema.code, notice.code, "{}", notice.rule);
            for (name, value) in notice.args {
                let kind = schema
                    .args
                    .iter()
                    .find_map(|(declared_name, kind)| (*declared_name == name).then_some(*kind))
                    .unwrap_or_else(|| panic!("undeclared notice argument {} {name}", notice.rule));
                assert!(
                    value_has_type(&value, kind),
                    "{} {name}: {value:?} is not {kind:?}",
                    notice.rule
                );
                witnessed.insert((notice.rule, name, kind));
            }
        }
        let declared: BTreeSet<_> = codes::NOTICE_ARGUMENT_SCHEMAS
            .iter()
            .flat_map(|schema| {
                schema
                    .args
                    .iter()
                    .map(move |(name, kind)| (schema.rule, *name, *kind))
            })
            .collect();
        assert_eq!(
            witnessed, declared,
            "every notice argument needs a real builder witness"
        );
    }

    #[test]
    fn argument_types_have_the_pages_machine_names() {
        use ArgType::*;
        for (kind, expected) in [
            (Bytes, "bytes"),
            (Path, "path"),
            (Version, "version"),
            (Count, "count"),
            (Time, "time"),
            (Text, "text"),
            (Names, "names"),
            (Platform, "platform"),
            (Console, "console"),
            (Container, "container"),
            (Expansion, "expansion"),
            (KnownFolder, "knownFolder"),
            (Place, "place"),
            (Tree, "tree"),
            (Verified, "verified"),
        ] {
            assert_eq!(serde_json::to_value(kind).unwrap(), expected);
        }
    }

    #[test]
    fn numeric_argument_types_do_not_coerce_text_or_negative_sizes() {
        assert!(!value_has_type(&ArgValue::Text("3".into()), ArgType::Count));
        assert!(!value_has_type(&ArgValue::Number(-1), ArgType::Bytes));
        assert!(!value_has_type(&ArgValue::Decimal(1.5), ArgType::Bytes));
        assert!(value_has_type(&ArgValue::Decimal(1.1), ArgType::Count));
        assert!(value_has_type(
            &ArgValue::Unsigned(u64::MAX),
            ArgType::Bytes
        ));
    }

    #[test]
    fn page_read_refusals_keep_their_values_and_exact_details() {
        for given in [f64::NAN, f64::INFINITY, f64::NEG_INFINITY] {
            let error = LauncherError::session(&SessionError::TextSize { given });
            assert_eq!(
                serde_json::to_value(error).unwrap()["args"]["given"],
                given.to_string()
            );
        }
        for (error, rule, args) in [
            (
                SessionError::LinkUnknown {
                    id: "not-a-link".into(),
                },
                "linkUnknown",
                json!({"id": "not-a-link"}),
            ),
            (
                SessionError::TextSize { given: 1.1 },
                "textSize",
                json!({"given": 1.1}),
            ),
        ] {
            let problem = LauncherError::session(&error);
            assert_eq!((problem.code, problem.rule), ("internal", rule));
            assert_eq!(serde_json::to_value(&problem.args).unwrap(), args);
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.actions, [Action::CopyDetails]);
        }
        let destination = DestinationError::Io {
            path: "/synthetic/destination".into(),
            source: io::Error::other("synthetic refused look"),
        };
        let problem = LauncherError::destination(&destination);
        assert_eq!((problem.code, problem.rule), ("io.failed", "io"));
        assert_eq!(
            serde_json::to_value(&problem.args).unwrap(),
            json!({"path": "/synthetic/destination"})
        );
        assert_eq!(problem.detail, destination.to_string());

        let payload = PayloadError::Damaged {
            name: "licenses/example.txt".into(),
            detail: "synthetic corruption".into(),
        };
        let problem = LauncherError::payload(&payload);
        assert_eq!(problem.code, "payload.damaged");
        assert_eq!(problem.rule, payload.rule());
        assert_eq!(
            serde_json::to_value(&problem.args).unwrap(),
            json!({"name": "licenses/example.txt"})
        );
        assert_eq!(problem.detail, payload.to_string());
    }

    #[test]
    fn identification_keeps_wrong_slot_and_container_arguments() {
        for (found, rule, args) in [
            (
                Some(Console::Nintendo64),
                "wrongSlot",
                json!({"found": "n64", "wanted": "gamecube"}),
            ),
            (None, "unknownConsole", json!({"wanted": "gamecube"})),
        ] {
            let error = IdentifyError::WrongSlot { found };
            let problem = LauncherError::identify(&error, Slot::Gamecube);
            assert_eq!((problem.code, problem.rule), ("source.wrongSlot", rule));
            assert_eq!(serde_json::to_value(&problem.args).unwrap(), args);
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(
                problem.actions,
                [Action::UseInOtherSlot, Action::ChooseSource]
            );
        }
        let problem = LauncherError::dump_refusal(DumpRefusal::UnsupportedContainer, Some("rvz"));
        assert_eq!(
            (problem.code, problem.rule),
            ("source.unsupportedContainer", "unsupportedContainer")
        );
        assert_eq!(
            serde_json::to_value(&problem.args).unwrap(),
            json!({"container": "rvz"})
        );
        let error = IdentifyError::Refused(DumpRefusal::HashMismatch);
        let problem = LauncherError::identify(&error, Slot::N64);
        assert_eq!(
            (problem.code, problem.rule),
            ("dump.hashMismatch", "hashMismatch")
        );
        assert!(problem.args.is_empty());
        assert_eq!(problem.detail, error.to_string());
        let error = IdentifyError::Read(MediaError::Io {
            path: "/synthetic/dump".into(),
            source: io::ErrorKind::NotFound.into(),
        });
        let problem = LauncherError::identify(&error, Slot::Dreamcast);
        assert_eq!((problem.code, problem.rule), ("io.failed", "io"));
        assert_eq!(
            serde_json::to_value(&problem.args).unwrap(),
            json!({"path": "/synthetic/dump"})
        );
        assert_eq!(problem.detail, error.to_string());
    }

    #[test]
    fn an_installed_launcher_refusal_uses_its_evidence_not_just_its_io_kind() {
        for (error, code, rule, args) in [
            (
                io::Error::new(
                    io::ErrorKind::InvalidInput,
                    FilesError::Link {
                        path: "/synthetic/copy".into(),
                    },
                ),
                "folder.links",
                "link",
                json!({"path": "/synthetic/copy"}),
            ),
            (
                io::Error::new(
                    io::ErrorKind::InvalidInput,
                    "synthetic file is no executable",
                ),
                "io.failed",
                "io",
                json!({}),
            ),
            (
                io::Error::new(
                    io::ErrorKind::NotFound,
                    "synthetic launcher copy is missing",
                ),
                "internal",
                "notOffered",
                json!({}),
            ),
            (
                io::Error::new(
                    io::ErrorKind::PermissionDenied,
                    FilesError::Io {
                        path: "/synthetic/copy".into(),
                        source: io::ErrorKind::PermissionDenied.into(),
                    },
                ),
                "io.failed",
                "io",
                json!({"path": "/synthetic/copy"}),
            ),
        ] {
            let problem = LauncherError::installed_launcher(&error);
            assert_eq!((problem.code, problem.rule), (code, rule));
            assert_eq!(crate::codes::installed_launcher(&error), code);
            assert_eq!(serde_json::to_value(&problem.args).unwrap(), args);
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
        }
    }

    #[test]
    fn request_refusals_keep_their_values_and_distinct_codes() {
        let path = PathBuf::from("/synthetic/game");
        for (error, code, rule, args) in [
            (
                SessionError::PlanUnknown {
                    plan: "p-19".into(),
                },
                "internal",
                "planUnknown",
                json!({"plan": "p-19"}),
            ),
            (
                SessionError::NotRecoverable { path: path.clone() },
                "internal",
                "notRecoverable",
                json!({"path": "/synthetic/game"}),
            ),
            (
                SessionError::PathRefused {
                    given: "relative\0path".into(),
                },
                "internal",
                "pathRefused",
                json!({"given": "relative\0path"}),
            ),
            (
                SessionError::PathNotGiven { path: path.clone() },
                "internal",
                "pathNotGiven",
                json!({"path": "/synthetic/game"}),
            ),
            (
                SessionError::NotChangeable { path: path.clone() },
                "internal",
                "notChangeable",
                json!({}),
            ),
            (
                SessionError::NoRuntime,
                "payload.damaged",
                "noRuntime",
                json!({}),
            ),
            (
                SessionError::NotOffered,
                "internal",
                "notOffered",
                json!({}),
            ),
            (SessionError::NoUpdate, "internal", "noUpdate", json!({})),
            (
                SessionError::NotesUnavailable {
                    version: "1.0.1".into(),
                },
                "internal",
                "notesUnavailable",
                json!({"version": "1.0.1"}),
            ),
            (
                SessionError::NoGameLog {
                    folder: path.clone(),
                },
                "internal",
                "noGameLog",
                json!({"folder": "/synthetic/game"}),
            ),
            (
                SessionError::Prefs(PrefsError::Busy),
                "io.failed",
                "prefsBusy",
                json!({}),
            ),
            (
                SessionError::Prefs(PrefsError::Files(FilesError::TooLarge { path, limit: 99 })),
                "io.failed",
                "tooLarge",
                json!({"path": "/synthetic/game", "limit": 99}),
            ),
            (
                SessionError::DefaultFolderUnavailable(DefaultFolderUnavailable),
                "internal",
                "defaultFoldersFull",
                json!({}),
            ),
        ] {
            let problem = LauncherError::session(&error);
            assert_eq!((problem.code, problem.rule), (code, rule));
            assert_eq!(serde_json::to_value(problem.args).unwrap(), args);
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
        }
        assert!(size_of::<SessionError>() <= MOST_ERROR_BYTES);
    }

    #[test]
    fn launch_settings_refusals_keep_their_values_and_offer_what_the_page_can_do() {
        let path = PathBuf::from("/synthetic/game/.gdl-launcher/launch.ini");
        let executable = PathBuf::from("/synthetic/game/gauntlet");
        for (error, code, rule, args, actions) in [
            (
                LaunchSettingsError::Lock(LockError::Busy),
                "lock.busy",
                "busy",
                json!({}),
                // Another launcher's job holds the lock: this request has no job to stop.
                json!(["retry"]),
            ),
            (
                LaunchSettingsError::Lock(LockError::Links { path: path.clone() }),
                "folder.links",
                "links",
                json!({"path": "/synthetic/game/.gdl-launcher/launch.ini"}),
                json!(["retry", "copyDetails"]),
            ),
            (
                LaunchSettingsError::Receipt(ReceiptError::GameMissing {
                    executable: executable.clone(),
                }),
                "game.missing",
                "gameMissing",
                json!({"executable": "/synthetic/game/gauntlet"}),
                json!(["chooseFolder", "copyDetails"]),
            ),
            (
                LaunchSettingsError::NewerLauncher {
                    found: "launch.ini (schema \"2\", minLauncher missing)".into(),
                },
                "state.newerLauncher",
                "newerLauncher",
                json!({}),
                json!(["play", "openInstalledLauncher", "openReleases"]),
            ),
            (
                LaunchSettingsError::Files(FilesError::TooLarge {
                    path: path.clone(),
                    limit: 65_536,
                }),
                "io.failed",
                "tooLarge",
                json!({"path": "/synthetic/game/.gdl-launcher/launch.ini", "limit": 65_536}),
                json!(["retry", "copyDetails"]),
            ),
        ] {
            let problem = LauncherError::launch_settings(&error);
            assert_eq!((problem.code, problem.rule), (code, rule), "{error}");
            assert_eq!(
                serde_json::to_value(&problem.args).unwrap(),
                args,
                "{error}"
            );
            assert_eq!(
                serde_json::to_value(&problem.actions).unwrap(),
                actions,
                "{error}"
            );
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
        }
    }

    #[test]
    fn play_refusals_keep_missing_programs_receipt_values_and_full_system_details() {
        let executable = PathBuf::from("/synthetic/game/gauntlet");
        for error in [
            LaunchError::Missing {
                executable: executable.clone(),
            },
            LaunchError::Receipt(ReceiptError::GameMissing { executable }),
        ] {
            let problem = LauncherError::launch(&error);
            assert_eq!(
                (problem.code, problem.rule),
                ("game.missing", "gameMissing")
            );
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                json!({"executable": "/synthetic/game/gauntlet"})
            );
            assert_eq!(problem.actions, [Action::ChooseFolder, Action::CopyDetails]);
            assert_eq!(problem.detail, error.to_string());
        }
        let error = LaunchError::Receipt(ReceiptError::OtherPlatform {
            platform: Platform::WindowsX64,
        });
        let problem = LauncherError::launch(&error);
        assert_eq!(
            serde_json::to_value(problem.args).unwrap(),
            json!({"platform": "windows-x64"})
        );
        assert_eq!(problem.detail, error.to_string());

        let detail = "synthetic system refused the start; ".repeat(20);
        let error = LaunchError::Start(io::Error::other(detail.clone()));
        let problem = LauncherError::launch(&error);
        assert_eq!((problem.code, problem.rule), ("game.startFailed", "start"));
        assert!(problem.args.is_empty());
        assert_eq!(
            problem.actions,
            [Action::Retry, Action::OpenLog, Action::CopyDetails]
        );
        assert_eq!(problem.changes, None);
        assert_eq!(problem.detail, error.to_string());
        assert!(problem.detail.contains(&detail));
    }

    #[test]
    fn folders_refused_before_play_keep_their_path_rule_and_diagnostic() {
        let path = PathBuf::from("/synthetic/refused");
        for (error, code, rule) in [
            (
                FolderError::Links { path: path.clone() },
                "folder.links",
                "links",
            ),
            (
                FolderError::NotDirectory { path: path.clone() },
                "folder.notDirectory",
                "notDirectory",
            ),
            (
                FolderError::Absent { path: path.clone() },
                "folder.notDirectory",
                "absent",
            ),
            (
                FolderError::Io {
                    path,
                    source: io::Error::other("synthetic refused look"),
                },
                "io.failed",
                "io",
            ),
        ] {
            let problem = LauncherError::folder(&error);
            assert_eq!((problem.code, problem.rule), (code, rule));
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                json!({"path": "/synthetic/refused"})
            );
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
        }
    }

    #[test]
    fn install_failures_keep_destination_actions_and_the_library_s_changes() {
        for (changes, expected) in [
            (Changes::None, ChangesView::None),
            (Changes::RolledBack, ChangesView::RolledBack),
            (Changes::Kept, ChangesView::Kept),
        ] {
            let failure = InstallFailure {
                error: InstallError::Blocked(Blocker::Space {
                    needed: 4096,
                    available: 2048,
                }),
                changes,
            };
            let problem = LauncherError::install(&failure);
            assert_eq!(problem.code, "space.insufficient");
            assert_eq!(problem.rule, "space");
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                json!({"needed": 4096, "available": 2048})
            );
            assert_eq!(problem.actions, [Action::ChooseFolder, Action::Retry]);
            assert_eq!(problem.changes, Some(expected));
            assert_eq!(problem.detail, failure.to_string());
        }
        for (blocker, expected) in blocker_cases() {
            let error = InstallError::Blocked(blocker);
            let problem = LauncherError::install_plan(&error);
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                expected["args"]
            );
            assert_eq!(problem.code, expected["code"].as_str().unwrap());
            assert_eq!(problem.rule, expected["rule"].as_str().unwrap());
            assert_eq!(problem.changes, None);
        }
    }

    #[test]
    fn nested_install_refusals_preserve_paths_and_their_own_details() {
        let path = PathBuf::from("/synthetic/file");
        for error in [
            InstallError::Destination(DestinationError::Io {
                path: path.clone(),
                source: io::ErrorKind::PermissionDenied.into(),
            }),
            InstallError::Destination(DestinationError::Files(FilesError::Link {
                path: path.clone(),
            })),
            InstallError::Image(MediaError::Io {
                path: path.clone(),
                source: io::ErrorKind::NotFound.into(),
            }),
            InstallError::Icon(IconError::Embed {
                path: path.clone(),
                source: io::ErrorKind::PermissionDenied.into(),
            }),
            InstallError::Icon(IconError::Rehash {
                path: path.clone(),
                source: io::ErrorKind::PermissionDenied.into(),
            }),
            InstallError::Lock(LockError::NoStateFolder { path: path.clone() }),
            InstallError::Files(FilesError::Exists { path: path.clone() }),
            InstallError::Io {
                path: path.clone(),
                source: io::ErrorKind::PermissionDenied.into(),
            },
        ] {
            let problem = LauncherError::install_plan(&error);
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                json!({"path": "/synthetic/file"})
            );
            assert_eq!(problem.rule, error.rule());
            assert_eq!(problem.detail, error.to_string());
        }
        let error = InstallError::Files(FilesError::NotRoot {
            name: "nested/root".into(),
        });
        assert_eq!(
            LauncherError::install_plan(&error).args["name"],
            ArgValue::Text("nested/root".into())
        );
    }

    #[test]
    fn runtime_and_section_refusals_keep_typed_counts_and_names() {
        for (error, expected) in [
            (
                PayloadError::TooManyEntries { count: 7 },
                json!({"count": 7}),
            ),
            (
                PayloadError::TooLarge { bytes: u64::MAX },
                json!({"bytes": u64::MAX}),
            ),
            (
                PayloadError::BuildInfoTooLarge { bytes: 1_048_577 },
                json!({"bytes": 1_048_577}),
            ),
            (
                PayloadError::Method {
                    name: "data/file.json".into(),
                    method: 12,
                },
                json!({"name": "data/file.json", "method": 12}),
            ),
            (
                PayloadError::OtherPlatform {
                    platform: Platform::LinuxX64,
                },
                json!({"platform": "linux-x64"}),
            ),
            (
                PayloadError::OtherVersion {
                    found: "1.0.1".into(),
                    expected: "1.0.0-beta".into(),
                },
                json!({"found": "1.0.1", "expected": "1.0.0-beta"}),
            ),
            (
                PayloadError::Version {
                    text: "unknown".into(),
                },
                json!({"text": "unknown"}),
            ),
            (
                PayloadError::Missing {
                    name: "VERSION".into(),
                },
                json!({"name": "VERSION"}),
            ),
            (
                PayloadError::Damaged {
                    name: "data/file.json".into(),
                    detail: "digest differs".into(),
                },
                json!({"name": "data/file.json"}),
            ),
        ] {
            let error = InstallError::Runtime(error);
            let problem = LauncherError::install_plan(&error);
            assert_eq!(problem.code, "payload.damaged");
            assert_eq!(problem.rule, error.rule());
            assert_eq!(serde_json::to_value(problem.args).unwrap(), expected);
            assert_eq!(problem.detail, error.to_string());
        }
        for (error, expected) in [
            (
                SectionsError::TableLength { len: u64::MAX },
                json!({"len": u64::MAX}),
            ),
            (SectionsError::Schema { found: 2 }, json!({"found": 2})),
            (
                SectionsError::ProgramLength {
                    recorded: 1000,
                    actual: 900,
                },
                json!({"recorded": 1000, "actual": 900}),
            ),
            (
                SectionsError::SectionPlace {
                    name: "runtime".into(),
                    offset: 100,
                    size: 200,
                    reason: "overlaps the table",
                },
                json!({"name": "runtime", "offset": 100, "size": 200}),
            ),
            (
                SectionsError::MissingSection {
                    name: "runtime".into(),
                },
                json!({"name": "runtime"}),
            ),
        ] {
            let direct = LauncherError::sections(&error);
            let nested =
                LauncherError::install_plan(&InstallError::Runtime(PayloadError::Sections(error)));
            assert_eq!(direct, nested);
            assert_eq!(serde_json::to_value(direct.args).unwrap(), expected);
        }
    }

    #[test]
    fn media_details_stay_out_of_word_arguments_and_are_never_truncated() {
        let detail = "disc parser diagnostic \u{1d11e}\n".repeat(MOST_ERROR_BYTES);
        let media = MediaError::GameCube {
            rule: GameCubeRule::OtherGame,
            detail: detail.clone().into(),
        };
        let problem = LauncherError::media(&media);
        assert_eq!(problem.code, "source.otherGame");
        assert_eq!(problem.rule, "otherGame");
        assert!(problem.args.is_empty());
        assert_eq!(problem.detail, detail);
        assert_eq!(problem.actions, [Action::ChooseSource]);
        let media = MediaError::Write {
            file: RelPath::parse("Gauntlet/file", &DISC_NAMES).unwrap(),
            source: io::ErrorKind::StorageFull.into(),
        };
        let problem = LauncherError::media(&media);
        assert_eq!(problem.code, "space.ranOut");
        assert_eq!(problem.args["file"], ArgValue::Text("Gauntlet/file".into()));
    }

    #[test]
    fn recovery_keeps_its_journals_and_never_offers_a_new_install_destination() {
        let path = PathBuf::from("/synthetic/gauntlet.exe");
        for (error, code, rule, args) in [
            (
                RecoverError::Game(GameUseError::NotWritable { path: path.clone() }),
                "folder.notWritable",
                "executableNotWritable",
                json!({"path": "/synthetic/gauntlet.exe"}),
            ),
            (
                RecoverError::Lock(LockError::Links { path: path.clone() }),
                "folder.links",
                "links",
                json!({"path": "/synthetic/gauntlet.exe"}),
            ),
            (
                RecoverError::Install(RecoveryError::Files(FilesError::TooLarge {
                    path,
                    limit: 7,
                })),
                "io.failed",
                "tooLarge",
                json!({"path": "/synthetic/gauntlet.exe", "limit": 7}),
            ),
            (
                RecoverError::UpdateInconsistent {
                    detail: "missing backup".into(),
                },
                "recover.failed",
                "inconsistent",
                json!({}),
            ),
        ] {
            let problem = LauncherError::recover(&error);
            assert_eq!((problem.code, problem.rule), (code, rule));
            assert_eq!(serde_json::to_value(problem.args).unwrap(), args);
            assert_eq!(problem.changes, Some(ChangesView::Kept));
            assert_eq!(problem.actions, [Action::Retry, Action::CopyDetails]);
            assert_eq!(problem.detail, error.to_string());
        }
        let error = RecoverError::OlderLauncher {
            running: "1.0.0-beta".into(),
            installed: "1.0.1".into(),
        };
        let problem = LauncherError::recover(&error);
        assert_eq!(
            serde_json::to_value(problem.args).unwrap(),
            json!({"running": "1.0.0-beta", "installed": "1.0.1"})
        );
    }

    #[test]
    fn release_refusals_keep_the_feed_values_and_time_as_utc() {
        for (error, args) in [
            (
                ReleaseError::Status {
                    status: 503,
                    url: "https://api.github.com/releases".into(),
                },
                json!({"status": 503, "url": "https://api.github.com/releases"}),
            ),
            (
                ReleaseError::RateLimited { reset_at: Some(60) },
                json!({"resetAt": 60, "until": "1970-01-01T00:01:00Z"}),
            ),
            (
                ReleaseError::UntrustedHost {
                    url: "http://refused.invalid".into(),
                },
                json!({"url": "http://refused.invalid"}),
            ),
            (
                ReleaseError::Redirects {
                    url: "https://api.github.com/releases".into(),
                },
                json!({"url": "https://api.github.com/releases"}),
            ),
            (
                ReleaseError::AssetList {
                    tag: "v1.0.1".into(),
                },
                json!({"tag": "v1.0.1"}),
            ),
            (
                ReleaseError::Incomplete {
                    asset: "launcher.zip".into(),
                },
                json!({"asset": "launcher.zip"}),
            ),
            (
                ReleaseError::Ambiguous {
                    asset: "launcher.zip".into(),
                },
                json!({"asset": "launcher.zip"}),
            ),
            (
                ReleaseError::Oversize {
                    asset: "launcher.zip".into(),
                },
                json!({"asset": "launcher.zip"}),
            ),
            (
                ReleaseError::Corrupt {
                    asset: "launcher.zip".into(),
                },
                json!({"asset": "launcher.zip"}),
            ),
            (
                ReleaseError::ChecksumMismatch {
                    asset: "launcher.zip".into(),
                },
                json!({"asset": "launcher.zip"}),
            ),
            (
                ReleaseError::Io {
                    path: "/synthetic/download".into(),
                    source: io::ErrorKind::StorageFull.into(),
                },
                json!({"path": "/synthetic/download"}),
            ),
        ] {
            let problem = LauncherError::release(&error);
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                args,
                "{error:?}"
            );
            assert_eq!(problem.rule, error.rule());
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
        }
        let error = ReleaseError::Failed {
            detail: "technical diagnostic 🙂".repeat(200).into(),
        };
        let problem = LauncherError::release(&error);
        assert_eq!(problem.detail, error.to_string());
        assert!(problem.args.is_empty());
        assert_eq!(problem.actions, [Action::Retry]);
    }

    #[test]
    fn update_refusals_keep_their_values_and_installation_actions() {
        for (error, args) in [
            (
                UpdateError::OlderLauncher {
                    running: "1.0.0-beta".into(),
                    installed: "1.0.1".into(),
                },
                json!({"running": "1.0.0-beta", "installed": "1.0.1"}),
            ),
            (
                UpdateError::InstalledNames {
                    name: "player-file".into(),
                },
                json!({"name": "player-file"}),
            ),
            (
                UpdateError::Unowned {
                    name: "player-file".into(),
                },
                json!({"name": "player-file"}),
            ),
            (
                UpdateError::OwnedFileChanged {
                    name: "runtime-file".into(),
                },
                json!({"name": "runtime-file"}),
            ),
            (
                UpdateError::Changed {
                    name: "runtime-file".into(),
                },
                json!({"name": "runtime-file"}),
            ),
            (
                UpdateError::CaseChange {
                    old: "data/a.json".into(),
                    new: "data/A.json".into(),
                },
                json!({"old": "data/a.json", "new": "data/A.json"}),
            ),
            (
                UpdateError::Space {
                    needed: u64::MAX,
                    available: 2,
                },
                json!({"needed": u64::MAX, "available": 2}),
            ),
            (
                UpdateError::JournalTooLarge { limit: 99 },
                json!({"limit": 99}),
            ),
            (
                UpdateError::Receipt(ReceiptError::OtherPlatform {
                    platform: Platform::LinuxX64,
                }),
                json!({"platform": "linux-x64"}),
            ),
            (
                UpdateError::Source(SectionsError::ProgramLength {
                    recorded: 20,
                    actual: 10,
                }),
                json!({"recorded": 20, "actual": 10}),
            ),
            (
                UpdateError::Runtime(PayloadError::Missing {
                    name: "VERSION".into(),
                }),
                json!({"name": "VERSION"}),
            ),
            (
                UpdateError::Release(ReleaseError::Incomplete {
                    asset: "launcher.zip".into(),
                }),
                json!({"asset": "launcher.zip"}),
            ),
            (
                UpdateError::Files(FilesError::TooLarge {
                    path: "/synthetic/file".into(),
                    limit: 99,
                }),
                json!({"path": "/synthetic/file", "limit": 99}),
            ),
        ] {
            let problem = LauncherError::update_plan(&error);
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                args,
                "{error:?}"
            );
            assert_eq!(problem.rule, error.rule());
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
            assert!(!problem.actions.contains(&Action::UseDefaultFolder));
        }
        for error in [
            UpdateError::Game(GameUseError::NotWritable {
                path: "/synthetic/game".into(),
            }),
            UpdateError::Recover(RecoverError::Game(GameUseError::NotWritable {
                path: "/synthetic/game".into(),
            })),
        ] {
            let problem = LauncherError::update_plan(&error);
            assert_eq!(problem.rule, "executableNotWritable");
            assert_eq!(
                serde_json::to_value(problem.args).unwrap(),
                json!({"path": "/synthetic/game"})
            );
            assert_eq!(problem.actions, [Action::Retry, Action::CopyDetails]);
            assert_eq!(problem.changes, None);
        }
        for (changes, expected) in [
            (Changes::None, ChangesView::None),
            (Changes::RolledBack, ChangesView::RolledBack),
            (Changes::Kept, ChangesView::Kept),
        ] {
            let failure = UpdateFailure {
                error: UpdateError::Space {
                    needed: 8,
                    available: 4,
                },
                changes,
                recovered: None,
            };
            let problem = LauncherError::update(&failure);
            assert_eq!(problem.code, "space.insufficient");
            assert_eq!(problem.actions, [Action::Retry, Action::CopyDetails]);
            assert_eq!(problem.changes, Some(expected));
        }
    }

    #[test]
    fn expansion_refusals_keep_their_values_and_full_diagnostic() {
        let path = PathBuf::from("/synthetic/expansion");
        let path_arg = json!({"path": "/synthetic/expansion"});
        let detail = "technical diagnostic \u{1d11e}\n".repeat(MOST_ERROR_BYTES);
        let mut cases = vec![
            (ExpansionError::Lock(LockError::Busy), json!({})),
            (ExpansionError::Game(GameUseError::Running), json!({})),
            (ExpansionError::Game(GameUseError::Missing), json!({})),
            (
                ExpansionError::Base {
                    detail: detail.clone().into(),
                },
                json!({}),
            ),
            (ExpansionError::NewerLauncher, json!({})),
            (
                ExpansionError::OlderLauncher {
                    running: "1.0.0".into(),
                    installed: "1.0.1".into(),
                },
                json!({"running": "1.0.0", "installed": "1.0.1"}),
            ),
            (ExpansionError::NewerReceipt, json!({})),
            (
                ExpansionError::TooLong { units: 181 },
                json!({"units": 181, "limit": 180}),
            ),
            (
                ExpansionError::Links { path: path.clone() },
                path_arg.clone(),
            ),
            (
                ExpansionError::Present { path: path.clone() },
                path_arg.clone(),
            ),
            (
                ExpansionError::Absent { path: path.clone() },
                path_arg.clone(),
            ),
            (
                ExpansionError::Foreign { path: path.clone() },
                path_arg.clone(),
            ),
            (ExpansionError::Conflict, json!({})),
            (
                ExpansionError::ReceiptUnreadable {
                    detail: detail.clone().into(),
                },
                json!({}),
            ),
            (
                ExpansionError::OtherVolume { path: path.clone() },
                path_arg.clone(),
            ),
            (
                ExpansionError::Dump(MediaError::Io {
                    path: path.clone(),
                    source: io::ErrorKind::PermissionDenied.into(),
                }),
                path_arg.clone(),
            ),
            (
                ExpansionError::Refused {
                    refusal: DumpRefusal::Unrecognized,
                },
                json!({}),
            ),
            (
                ExpansionError::TooManyTracks { tracks: 100 },
                json!({"tracks": 100}),
            ),
            (ExpansionError::Damaged { damage: 3 }, json!({"damage": 3})),
            (
                ExpansionError::Space {
                    needed: u64::MAX,
                    available: 2,
                },
                json!({"needed": u64::MAX, "available": 2}),
            ),
            (
                ExpansionError::SpaceForRepair {
                    needed: u64::MAX,
                    available: 2,
                    freed: 3,
                },
                json!({"needed": u64::MAX, "available": 2, "freed": 3}),
            ),
            (
                ExpansionError::InUse { path: path.clone() },
                path_arg.clone(),
            ),
            (
                ExpansionError::Taken { path: path.clone() },
                path_arg.clone(),
            ),
            (
                ExpansionError::Inconsistent {
                    detail: detail.clone().into(),
                },
                json!({}),
            ),
            (
                ExpansionError::Files(FilesError::TooLarge {
                    path: path.clone(),
                    limit: 99,
                }),
                json!({"path": "/synthetic/expansion", "limit": 99}),
            ),
            (
                ExpansionError::Io {
                    path: path.clone(),
                    source: io::ErrorKind::StorageFull.into(),
                },
                path_arg.clone(),
            ),
            (
                ExpansionError::Game(GameUseError::Io {
                    path: path.clone(),
                    source: io::ErrorKind::PermissionDenied.into(),
                }),
                path_arg.clone(),
            ),
            (
                ExpansionError::Recover(RecoverError::OlderLauncher {
                    running: "1.0.0".into(),
                    installed: "1.0.1".into(),
                }),
                json!({"running": "1.0.0", "installed": "1.0.1"}),
            ),
        ];
        cases.extend(ExpansionRefusal::ALL.into_iter().map(|refusal| {
            (
                ExpansionError::Left {
                    refusal,
                    detail: detail.clone().into(),
                },
                json!({}),
            )
        }));
        cases.extend(
            [PlayerFiles::Dump, PlayerFiles::Saves, PlayerFiles::Settings]
                .into_iter()
                .map(|what| {
                    (
                        ExpansionError::PlayerFilesInside {
                            what,
                            path: path.clone(),
                        },
                        path_arg.clone(),
                    )
                }),
        );
        for (error, args) in cases {
            let problem = LauncherError::expansion_plan(&error, Expansion::N64);
            assert_eq!(
                serde_json::to_value(&problem.args).unwrap(),
                args,
                "{error:?}"
            );
            assert_eq!(problem.rule, error.rule());
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
        }
    }

    #[test]
    fn extraction_and_verification_refusals_keep_their_nested_values() {
        let path = PathBuf::from("/synthetic/expansion");
        let path_arg = json!({"path": "/synthetic/expansion"});
        let detail = "technical diagnostic \u{1d11e}\n".repeat(MOST_ERROR_BYTES);
        let mut cases = vec![
            (
                ExpansionError::Extract(ExtractError::Media(MediaError::Io {
                    path: path.clone(),
                    source: io::ErrorKind::PermissionDenied.into(),
                })),
                path_arg.clone(),
            ),
            (
                ExpansionError::Extract(ExtractError::Files(FilesError::TooLarge {
                    path: path.clone(),
                    limit: 99,
                })),
                json!({"path": "/synthetic/expansion", "limit": 99}),
            ),
            (
                ExpansionError::Extract(ExtractError::Io {
                    path: path.clone(),
                    source: io::ErrorKind::StorageFull.into(),
                }),
                path_arg.clone(),
            ),
            (
                ExpansionError::Extract(ExtractError::Changed {
                    path: "map/world.wad".into(),
                }),
                json!({"path": "map/world.wad"}),
            ),
            (
                ExpansionError::Extract(ExtractError::Refused {
                    refusal: DumpRefusal::Unrecognized,
                }),
                json!({}),
            ),
            (
                ExpansionError::Verify(VerifyError::Links { path: path.clone() }),
                path_arg.clone(),
            ),
            (
                ExpansionError::Verify(VerifyError::Manifest {
                    path: path.clone(),
                    detail: detail.clone().into(),
                }),
                path_arg.clone(),
            ),
            (
                ExpansionError::Verify(VerifyError::TooLarge { path: path.clone() }),
                path_arg.clone(),
            ),
            (
                ExpansionError::Verify(VerifyError::Io {
                    path: path.clone(),
                    source: io::ErrorKind::StorageFull.into(),
                }),
                path_arg,
            ),
        ];
        cases.extend(
            [
                TreeRule::Duplicate,
                TreeRule::FolderCase,
                TreeRule::Conflict,
            ]
            .into_iter()
            .map(|rule| {
                (
                    ExpansionError::Extract(ExtractError::Tree {
                        rule,
                        detail: detail.clone().into(),
                    }),
                    json!({}),
                )
            }),
        );
        cases.extend(
            [
                NativeRule::TableMissing,
                NativeRule::TooLarge,
                NativeRule::DiskTruncated,
            ]
            .into_iter()
            .map(|rule| {
                (
                    ExpansionError::Extract(ExtractError::Native {
                        rule,
                        detail: detail.clone().into(),
                    }),
                    json!({}),
                )
            }),
        );
        cases.extend(
            [
                FingerprintRule::Missing,
                FingerprintRule::Unexpected,
                FingerprintRule::Digest,
            ]
            .into_iter()
            .map(|rule| {
                (
                    ExpansionError::Extract(ExtractError::Fingerprint {
                        path: "map/world.wad".into(),
                        rule,
                    }),
                    json!({"path": "map/world.wad"}),
                )
            }),
        );
        for (error, args) in cases {
            let problem = LauncherError::expansion_plan(&error, Expansion::Dreamcast);
            assert_eq!(
                serde_json::to_value(&problem.args).unwrap(),
                args,
                "{error:?}"
            );
            assert_eq!(problem.rule, error.rule());
            assert_eq!(problem.detail, error.to_string());
            assert_eq!(problem.changes, None);
        }
    }

    #[test]
    fn a_wrong_slot_without_a_console_has_its_own_rule() {
        for expansion in Expansion::ALL {
            for found in [
                None,
                Some(Console::GameCube),
                Some(Console::Nintendo64),
                Some(Console::Dreamcast),
            ] {
                let error = ExpansionError::WrongSlot { found };
                let problem = LauncherError::expansion_plan(&error, expansion);
                let mut args = json!({"wanted": expansion.console().as_str()});
                if let Some(found) = found {
                    args["found"] = json!(found.as_str());
                }
                assert_eq!(serde_json::to_value(&problem.args).unwrap(), args);
                assert_eq!(problem.code, "source.wrongSlot");
                assert_eq!(
                    problem.rule,
                    if found.is_some() {
                        "wrongSlot"
                    } else {
                        "unknownConsole"
                    }
                );
                assert_eq!(
                    problem.actions,
                    [Action::UseInOtherSlot, Action::ChooseSource]
                );
                assert_eq!(problem.detail, error.to_string());
                assert_eq!(problem.changes, None);
            }
        }
    }

    #[test]
    fn expansion_failures_keep_installation_actions_and_the_changes_left() {
        for error in [
            ExpansionError::Game(GameUseError::NotWritable {
                path: "/synthetic/game".into(),
            }),
            ExpansionError::Recover(RecoverError::Game(GameUseError::NotWritable {
                path: "/synthetic/game".into(),
            })),
        ] {
            let problem = LauncherError::expansion_plan(&error, Expansion::N64);
            assert_eq!(problem.code, "folder.notWritable");
            assert_eq!(problem.rule, "executableNotWritable");
            assert_eq!(
                serde_json::to_value(&problem.args).unwrap(),
                json!({"path": "/synthetic/game"})
            );
            assert_eq!(problem.actions, [Action::Retry, Action::CopyDetails]);
            assert_eq!(problem.changes, None);
        }
        for (error, code, actions) in [
            (
                ExpansionError::Links {
                    path: "/synthetic/link".into(),
                },
                "folder.links",
                vec![Action::Retry, Action::CopyDetails],
            ),
            (
                ExpansionError::Space {
                    needed: 8,
                    available: 4,
                },
                "space.insufficient",
                vec![Action::Retry, Action::CopyDetails],
            ),
            (
                ExpansionError::Io {
                    path: "/synthetic/tree".into(),
                    source: io::ErrorKind::StorageFull.into(),
                },
                "space.ranOut",
                vec![Action::Retry, Action::CopyDetails],
            ),
            (
                ExpansionError::SpaceForRepair {
                    needed: 8,
                    available: 4,
                    freed: 8,
                },
                "expansion.spaceForRepair",
                vec![Action::RemoveThenAdd, Action::CopyDetails],
            ),
            (
                ExpansionError::NewerReceipt,
                "state.newerLauncher",
                vec![Action::OpenReleases],
            ),
            (
                ExpansionError::Lock(LockError::Busy),
                "lock.busy",
                vec![Action::Stop],
            ),
            (
                ExpansionError::Game(GameUseError::Running),
                "game.running",
                vec![Action::Stop],
            ),
            (
                ExpansionError::InUse {
                    path: "/synthetic/tree".into(),
                },
                "expansion.inUse",
                vec![Action::Retry, Action::CopyDetails],
            ),
            (
                ExpansionError::Taken {
                    path: "/synthetic/tree".into(),
                },
                "recover.failed",
                vec![Action::Retry, Action::CopyDetails],
            ),
        ] {
            let problem = LauncherError::expansion_plan(&error, Expansion::N64);
            assert_eq!(problem.code, code, "{error:?}");
            assert_eq!(problem.actions, actions, "{error:?}");
            assert_eq!(problem.changes, None);
        }
        for (changes, expected) in [
            (Changes::None, ChangesView::None),
            (Changes::RolledBack, ChangesView::RolledBack),
            (Changes::Kept, ChangesView::Kept),
        ] {
            let failure = ExpansionFailure {
                error: ExpansionError::Recover(RecoverError::Game(GameUseError::NotWritable {
                    path: "/synthetic/game".into(),
                })),
                changes,
                checked: None,
            };
            let problem = LauncherError::expansion(&failure, Expansion::Dreamcast);
            assert_eq!(problem.code, "folder.notWritable");
            assert_eq!(problem.rule, "executableNotWritable");
            assert_eq!(problem.changes, Some(expected));
        }
    }

    #[test]
    fn native_io_failures_do_not_invent_wording_arguments() {
        let detail = "native operation refused \u{1d11e}\n".repeat(MOST_ERROR_BYTES);
        for kind in [
            std::io::ErrorKind::PermissionDenied,
            std::io::ErrorKind::NotFound,
            std::io::ErrorKind::Other,
        ] {
            let error = std::io::Error::new(kind, detail.clone());
            let problem = LauncherError::io(&error);
            assert_eq!(problem.code, "io.failed");
            assert_eq!(problem.rule, "io");
            assert!(problem.args.is_empty());
            assert_eq!(problem.actions, [Action::Retry, Action::CopyDetails]);
            assert_eq!(problem.changes, None);
            assert_eq!(problem.detail, detail);
        }
    }

    #[test]
    fn page_check_refusals_keep_their_distinct_rules() {
        for (error, rule) in [
            (SessionError::NotChecking, "notChecking"),
            (SessionError::Checking, "checking"),
        ] {
            let problem = LauncherError::session(&error);
            assert_eq!(error.rule(), rule);
            assert_eq!(problem.code, "internal");
            assert_eq!(problem.rule, rule);
            assert!(problem.args.is_empty());
            assert_eq!(problem.actions, [Action::CopyDetails]);
            assert_eq!(problem.changes, None);
            assert_eq!(problem.detail, error.to_string());
            assert!(problem.detail.len() <= MOST_ERROR_BYTES);
        }
    }

    #[test]
    fn session_failures_keep_their_rule_arguments_and_full_diagnostic() {
        let long_text = "unexpected \u{1d11e} bytes\n".repeat(MOST_ERROR_BYTES);
        let cases = [
            (SessionError::JobRunning, "jobRunning", json!({})),
            (
                SessionError::JobUnknown {
                    job: long_text.clone(),
                },
                "jobUnknown",
                json!({"job": long_text}),
            ),
            (
                SessionError::Panicked {
                    detail: long_text.clone().into(),
                },
                "panicked",
                json!({}),
            ),
        ];
        for (error, rule, args) in cases {
            let problem = LauncherError::session(&error);
            assert_eq!(error.rule(), rule);
            assert_eq!(problem.code, "internal");
            assert_eq!(problem.rule, rule);
            assert_eq!(serde_json::to_value(&problem.args).unwrap(), args);
            assert_eq!(problem.actions, [Action::CopyDetails]);
            assert_eq!(problem.changes, None);
            assert_eq!(problem.detail, error.to_string());
            if rule != "jobRunning" {
                assert!(problem.detail.ends_with(&long_text));
            }
            assert!(std::error::Error::source(&error).is_none());
        }
        assert!(size_of::<SessionError>() <= MOST_ERROR_BYTES);
        assert!(size_of::<LauncherError>() <= MOST_ERROR_BYTES);
    }

    #[test]
    fn held_jobs_offer_stop_without_claiming_a_change() {
        for (hold, code, rule, detail) in [
            (
                Hold::GameRunning,
                "game.running",
                "running",
                "Close the game before changing its installation",
            ),
            (
                Hold::LockBusy,
                "lock.busy",
                "busy",
                "Another job is using this installation",
            ),
        ] {
            let problem = LauncherError::hold(hold);
            assert_eq!(problem.code, code);
            assert_eq!(problem.rule, rule);
            assert!(problem.args.is_empty());
            assert_eq!(problem.actions, [Action::Stop]);
            assert_eq!(problem.changes, None);
            assert_eq!(problem.detail, detail);
        }
    }

    /// Synthetic findings, with their independent expected wire values.
    pub(crate) fn blocker_cases() -> Vec<(Blocker, Value)> {
        let path = PathBuf::from(r"C:\Users\Player\Games\Gauntlet Dark Legacy");
        let path_arg = json!({"path": path.to_str().unwrap()});
        vec![
            (
                Blocker::Unsupported {
                    native_machine: 0xAA64,
                },
                json!({
                    "code": "system.unsupported", "rule": "unsupported", "args": {"nativeMachine": 43620},
                }),
            ),
            (
                Blocker::ReservedName {
                    name: "installation.json",
                },
                json!({
                    "code": "folder.otherInstaller", "rule": "reservedName", "args": {"name": "installation.json"},
                }),
            ),
            (
                Blocker::Unreachable { path: path.clone() },
                json!({
                    "code": "folder.notDirectory", "rule": "unreachable", "args": path_arg,
                }),
            ),
            (
                Blocker::NotDirectory { path: path.clone() },
                json!({
                    "code": "folder.notDirectory", "rule": "notDirectory", "args": path_arg,
                }),
            ),
            (
                Blocker::Links { path: path.clone() },
                json!({
                    "code": "folder.links", "rule": "links", "args": path_arg,
                }),
            ),
            (
                Blocker::InsideInstallation { path: path.clone() },
                json!({
                    "code": "folder.insideInstallation", "rule": "insideInstallation", "args": path_arg,
                }),
            ),
            (
                Blocker::OtherInstaller {
                    markers: vec!["installation.json", ".gdl-update.lock"],
                },
                json!({
                    "code": "folder.otherInstaller", "rule": "otherInstaller",
                    "args": {"markers": "installation.json, .gdl-update.lock"},
                }),
            ),
            (
                Blocker::Collision {
                    names: vec!["Gauntlet".into(), "gauntlet.exe".into()],
                },
                json!({
                    "code": "folder.collision", "rule": "collision", "args": {"names": "Gauntlet, gauntlet.exe"},
                }),
            ),
            (
                Blocker::TooLong { units: 181 },
                json!({
                    "code": "path.tooLong", "rule": "tooLong", "args": {"units": 181, "limit": 180},
                }),
            ),
            (
                Blocker::NotWritable { path: path.clone() },
                json!({
                    "code": "folder.notWritable", "rule": "notWritable", "args": path_arg,
                }),
            ),
            (
                Blocker::IgnoresCase { path: path.clone() },
                json!({
                    "code": "folder.ignoresCase", "rule": "ignoresCase", "args": path_arg,
                }),
            ),
            (
                Blocker::Noexec { path },
                json!({
                    "code": "folder.noexec", "rule": "noexec", "args": path_arg,
                }),
            ),
            (
                Blocker::Space {
                    needed: 4096,
                    available: 2048,
                },
                json!({
                    "code": "space.insufficient", "rule": "space", "args": {"needed": 4096, "available": 2048},
                }),
            ),
        ]
    }

    /// Every kind of destination warning, without any system reads.
    pub(crate) fn warning_cases() -> Vec<(Warning, Value)> {
        let path = PathBuf::from(r"C:\Users\Player\Games\Gauntlet Dark Legacy");
        vec![
            (
                Warning::CloudSynced { path: path.clone() },
                json!({
                    "code": "folder.cloudSynced", "rule": "cloudSynced", "args": {"path": path.to_str().unwrap()},
                }),
            ),
            (
                Warning::Protected {
                    folder: KnownFolder::Documents,
                    path: path.clone(),
                },
                json!({
                    "code": "folder.protected", "rule": "protected",
                    "args": {"folder": "documents", "path": path.to_str().unwrap()},
                }),
            ),
            (
                Warning::NonAsciiOldWindows { build: 17763 },
                json!({
                    "code": "folder.nonAsciiOldWindows", "rule": "nonAsciiOldWindows", "args": {"build": 17763},
                }),
            ),
            (
                Warning::LegendsCopy {
                    expansion: Expansion::N64,
                    levels: PathBuf::from(r"C:\Users\Player\Games\Gauntlet Dark Legacy\n64"),
                },
                json!({
                    "code": "expansion.shadowed", "rule": "legendsCopy",
                    "args": {"expansion": "n64", "levels": r"C:\Users\Player\Games\Gauntlet Dark Legacy\n64"},
                }),
            ),
        ]
    }

    #[test]
    fn every_destination_refusal_builds_its_finding() {
        for (blocker, expected) in blocker_cases() {
            assert_eq!(
                serde_json::to_value(LauncherError::finding(&blocker)).unwrap(),
                expected
            );
        }
    }

    #[test]
    fn every_destination_warning_keeps_its_own_rule_and_values() {
        for (warning, expected) in warning_cases() {
            assert_eq!(
                serde_json::to_value(LauncherError::warning(&warning)).unwrap(),
                expected
            );
        }
        for (folder, name) in [
            (KnownFolder::Documents, "documents"),
            (KnownFolder::Desktop, "desktop"),
            (KnownFolder::Pictures, "pictures"),
            (KnownFolder::Videos, "videos"),
            (KnownFolder::Music, "music"),
        ] {
            let warning = Warning::Protected {
                folder,
                path: PathBuf::from("/synthetic"),
            };
            assert_eq!(
                LauncherError::warning(&warning).args["folder"],
                ArgValue::Text(name.into())
            );
        }
        let warning = Warning::LegendsCopy {
            expansion: Expansion::Dreamcast,
            levels: PathBuf::from("/synthetic/levels"),
        };
        assert_eq!(
            LauncherError::warning(&warning).args["expansion"],
            ArgValue::Text("dreamcast".into())
        );
    }

    #[test]
    fn byte_counts_keep_the_full_unsigned_range() {
        for number in [0, i64::MAX as u64, i64::MAX as u64 + 1, u64::MAX] {
            let finding = LauncherError::finding(&Blocker::Space {
                needed: number,
                available: number,
            });
            let value: Value =
                serde_json::from_str(&serde_json::to_string(&finding).unwrap()).unwrap();
            assert_eq!(value["args"]["needed"].as_u64(), Some(number));
            assert_eq!(value["args"]["available"].as_u64(), Some(number));
        }
        let value = serde_json::to_value(LauncherError::finding(&Blocker::TooLong {
            units: usize::MAX,
        }))
        .unwrap();
        assert_eq!(
            value["args"]["units"].as_u64(),
            Some(u64::try_from(usize::MAX).unwrap())
        );
        assert!(size_of::<LauncherError>() <= MOST_ERROR_BYTES);
    }

    #[cfg(windows)]
    #[test]
    fn paths_lose_their_verbatim_prefix() {
        for (path, expected) in [
            (r"\\?\C:\Games\ä", r"C:\Games\ä"),
            (r"\\?\UNC\server\share\ä", r"\\server\share\ä"),
        ] {
            let blocker = Blocker::Links {
                path: PathBuf::from(path),
            };
            let warning = Warning::CloudSynced {
                path: PathBuf::from(path),
            };
            assert_eq!(
                LauncherError::finding(&blocker).args["path"],
                ArgValue::Text(expected.into())
            );
            assert_eq!(
                LauncherError::warning(&warning).args["path"],
                ArgValue::Text(expected.into())
            );
        }
    }

    #[cfg(unix)]
    #[test]
    fn non_unicode_paths_are_lossy_display_text_only() {
        use std::ffi::OsString;
        use std::os::unix::ffi::OsStringExt;

        let path = PathBuf::from(OsString::from_vec(b"/synthetic/\xff".to_vec()));
        let blocker = Blocker::Links { path: path.clone() };
        let warning = Warning::CloudSynced { path };
        assert_eq!(
            LauncherError::finding(&blocker).args["path"],
            ArgValue::Text("/synthetic/\u{fffd}".into())
        );
        assert_eq!(
            LauncherError::warning(&warning).args["path"],
            ArgValue::Text("/synthetic/\u{fffd}".into())
        );
    }

    #[test]
    fn the_error_serialises_to_the_documented_shape() {
        let error = LauncherError {
            code: "space.insufficient",
            rule: "space",
            args: BTreeMap::from([
                ("needed", ArgValue::Number(4096)),
                ("available", ArgValue::Number(2048)),
                (
                    "path",
                    ArgValue::Text("C:\\Games\\Gauntlet Dark Legacy".into()),
                ),
            ]),
            changes: Some(ChangesView::RolledBack),
            actions: vec![Action::ChooseFolder, Action::Retry],
            detail: "The volume has insufficient free bytes".into(),
        };
        assert_eq!(
            serde_json::to_string(&error).unwrap(),
            concat!(
                r#"{"code":"space.insufficient","rule":"space","args":{"available":2048,"needed":4096,"path":"C:\\Games\\Gauntlet Dark Legacy"},"#,
                r#""changes":"rolledBack","actions":["chooseFolder","retry"],"detail":"The volume has insufficient free bytes"}"#,
            )
        );
        assert!(size_of::<LauncherError>() <= MOST_ERROR_BYTES);
    }

    #[test]
    fn no_job_changes_are_distinct_from_a_job_that_changed_nothing() {
        let mut error = LauncherError {
            code: "game.startFailed",
            rule: "start",
            args: BTreeMap::new(),
            changes: None,
            actions: vec![Action::Retry, Action::OpenLog, Action::CopyDetails],
            detail: "The system refused to start the game".into(),
        };
        let mut expected = json!({
            "code": "game.startFailed", "rule": "start", "args": {},
            "actions": ["retry", "openLog", "copyDetails"],
            "detail": "The system refused to start the game",
        });
        assert_eq!(serde_json::to_value(&error).unwrap(), expected);
        error.changes = Some(ChangesView::None);
        expected["changes"] = json!("none");
        assert_eq!(serde_json::to_value(&error).unwrap(), expected);
    }

    #[test]
    fn arguments_keep_their_text_and_signed_integer_values() {
        for (value, expected) in [
            (ArgValue::Text("ä\"<path>\n".into()), json!("ä\"<path>\n")),
            (ArgValue::Number(i64::MIN), json!(i64::MIN)),
            (ArgValue::Number(0), json!(0)),
            (ArgValue::Number(i64::MAX), json!(i64::MAX)),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), expected);
        }
    }

    #[test]
    fn changes_and_actions_use_the_pages_machine_names() {
        for (value, name) in [
            (ChangesView::None, "none"),
            (ChangesView::RolledBack, "rolledBack"),
            (ChangesView::Kept, "kept"),
            (ChangesView::Committed, "committed"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
        }
        for (value, name) in [
            (Action::Retry, "retry"),
            (Action::ChooseFolder, "chooseFolder"),
            (Action::UseDefaultFolder, "useDefaultFolder"),
            (Action::UseSuggestedFolder, "useSuggestedFolder"),
            (Action::ChooseSource, "chooseSource"),
            (Action::UseInOtherSlot, "useInOtherSlot"),
            (Action::OpenInstalledLauncher, "openInstalledLauncher"),
            (Action::OpenReleases, "openReleases"),
            (Action::OpenLog, "openLog"),
            (Action::CopyDetails, "copyDetails"),
            (Action::Play, "play"),
            (Action::Stop, "stop"),
            (Action::RemoveThenAdd, "removeThenAdd"),
            (Action::Update, "update"),
            (Action::Continue, "continue"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
        }
    }
}
