//! What an automatic run does: play, update with the scroll, or open the window, from what the
//! folder, its launch settings, a bounded update check and the remembered refusal say.

use std::path::PathBuf;
use std::sync::Arc;
use std::sync::mpsc::{self, Receiver, RecvTimeoutError};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use gdl_install::{is_utc_text, utc_text};
use gdl_release::{MAX_CLOCK_SKEW, READ_TIMEOUT, Version};

use crate::error::ChangesView;
use crate::job::{JobEvent, JobResult, Outcome};
use crate::log::Level;
use crate::mode::Mode;
use crate::prefs::HeldUpdate;
use crate::session::Session;
use crate::view::update::{UpdateOffer, UpdateStatus};

/// The longest an automatic run waits for an update check before it plays; the check goes on
/// and keeps its answer for the next start.
pub const AUTO_CHECK_WAIT: Duration = Duration::from_secs(5);
/// The longest an automatic run that played without the check's answer stays, with no window, for
/// the check to end and keep its answer for the next start: four of the feed's request steps.
pub const AUTO_CHECK_FINISH: Duration = Duration::from_secs(4 * READ_TIMEOUT.as_secs());
/// How long an update the automatic run could not apply is left before it is tried again.
pub const AUTO_UPDATE_RETRY: Duration = Duration::from_secs(24 * 60 * 60);

/// The name of the thread an automatic run's update check runs on.
const CHECK_THREAD: &str = "update-check";

/// What the bounded check answered.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum CheckAnswer {
    /// The feed's release, newer than the installation: the one update an automatic run applies.
    Release { version: Version },
    /// Nothing for an automatic run to apply: no update, or one from this launcher file or
    /// another, which the window offers instead.
    Nothing,
    /// The check could not be made or answered: a refused folder and a rate limit among them.
    Failed,
    /// No answer within the bound; the check goes on and keeps what it finds.
    Late,
}

/// The run's inputs.
#[derive(Debug)]
pub struct AutomaticInputs<'a> {
    /// The mode of the folder the run opened, its own.
    pub mode: Mode,
    /// Whether the installation's launch settings, read again by the run, say to update.
    pub automatic_updates: bool,
    /// What the bounded update check answered.
    pub answer: CheckAnswer,
    /// The update an automatic run last could not apply there, as the per-user record holds it.
    pub held: Option<&'a HeldUpdate>,
    /// When the run decides.
    pub now: SystemTime,
}

/// What the run does.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum AutomaticCourse {
    /// Starts the game without a window.
    Play,
    /// Applies the release on the scroll, then plays.
    Update { version: Version },
    /// Opens the window as an ordinary start, without playing.
    OpenWindow,
}

/// Decides the course. A recover or invalid folder opens the window. Settings off, any answer but
/// a release, or a release held less than AUTO_UPDATE_RETRY ago, plays; so does a release for an
/// installation this launcher may not change, which its plan could only refuse.
pub fn course(inputs: &AutomaticInputs<'_>) -> AutomaticCourse {
    match (inputs.mode, &inputs.answer) {
        (Mode::Recover | Mode::Invalid, _) => AutomaticCourse::OpenWindow,
        (Mode::Launch | Mode::Update, CheckAnswer::Release { version })
            if inputs.automatic_updates
                && !inputs
                    .held
                    .is_some_and(|held| holds_back(held, version, inputs.now)) =>
        {
            AutomaticCourse::Update {
                version: version.clone(),
            }
        }
        _ => AutomaticCourse::Play,
    }
}

/// Whether `held` holds the release `version` back at `now`: the same release by its text, held
/// no more than MAX_CLOCK_SKEW after `now` and less than AUTO_UPDATE_RETRY before it, as the update
/// check's own answer is kept. Times written as the launcher writes them sort as the moments they
/// name, so they are compared as text; a time written otherwise holds nothing back, and a clock
/// set back never makes a hold outlast its retry.
fn holds_back(held: &HeldUpdate, version: &Version, now: SystemTime) -> bool {
    let since = utc_text(now.checked_sub(AUTO_UPDATE_RETRY).unwrap_or(UNIX_EPOCH));
    let until = utc_text(
        now.checked_add(Duration::from_secs(MAX_CLOCK_SKEW))
            .unwrap_or(now),
    );
    let at = held.at.as_str();
    held.version == version.to_string()
        && is_utc_text(at)
        && since.as_str() < at
        && at <= until.as_str()
}

/// An automatic update job's end, as its last event tells it, with the release the run set out
/// to apply.
#[derive(Clone, Copy, Debug)]
pub struct JobFinished<'a> {
    /// The release the run planned the job to apply.
    pub release: &'a Version,
    /// How the job ended.
    pub outcome: Outcome,
    /// What it left of the installation.
    pub changes: ChangesView,
    /// What it reported.
    pub result: Option<&'a JobResult>,
}

impl<'a> JobFinished<'a> {
    /// The job's end when `event` is its last, for a run that set out to apply `release`.
    pub fn of(release: &'a Version, event: &'a JobEvent) -> Option<JobFinished<'a>> {
        match event {
            JobEvent::Finished {
                outcome,
                changes,
                result,
                ..
            } => Some(JobFinished {
                release,
                outcome: *outcome,
                changes: *changes,
                result: result.as_ref(),
            }),
            _ => None,
        }
    }
}

/// What follows an automatic job's end.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum AfterAutomaticJob {
    /// Starts the installation's new launcher copy, which plays once this process has gone.
    HandOver,
    /// Plays from this process, holding the release back first when it was not applied.
    Play { hold: Option<Version> },
    /// Keeps the window on the job's end, without playing.
    Keep,
}

/// Hand over when the job says so; play after a refusal, failure or stop that left nothing
/// changed or rolled back, holding its version; keep the window when changes were kept.
///
/// Changes kept come first: the game is never started over an installation left half-changed. A
/// failure whose recovery committed an earlier change leaves the installation whole, so it plays
/// as one that changed nothing. An update that stands, applied here or found already applied,
/// plays without a hold, since nothing was refused. A result an update never gives keeps the
/// window, as the run set out to do nothing else.
pub fn after_job(finished: &JobFinished<'_>) -> AfterAutomaticJob {
    if finished.changes == ChangesView::Kept {
        return AfterAutomaticJob::Keep;
    }
    match (finished.outcome, finished.result) {
        (
            _,
            Some(
                JobResult::Updated {
                    hand_over: true, ..
                }
                | JobResult::AlreadyCurrent {
                    hand_over: true, ..
                }
                | JobResult::Recovered {
                    hand_over: true, ..
                },
            ),
        ) => AfterAutomaticJob::HandOver,
        (
            Outcome::Succeeded,
            Some(JobResult::Updated { .. } | JobResult::AlreadyCurrent { .. }),
        ) => AfterAutomaticJob::Play { hold: None },
        (Outcome::Failed | Outcome::Cancelled, None | Some(JobResult::Recovered { .. })) => {
            AfterAutomaticJob::Play {
                hold: Some(finished.release.clone()),
            }
        }
        _ => AfterAutomaticJob::Keep,
    }
}

/// A bounded update check: its answer, and the check still under way when it had none in time.
#[derive(Debug)]
pub struct BoundedCheck {
    /// What the check answered within its bound, or [`CheckAnswer::Late`].
    pub answer: CheckAnswer,
    /// The check still under way, when its answer was late.
    pub pending: Option<PendingCheck>,
}

impl BoundedCheck {
    /// A check that gave `answer` and is over.
    fn over(answer: CheckAnswer) -> BoundedCheck {
        BoundedCheck {
            answer,
            pending: None,
        }
    }
}

/// An update check still under way after its bound. It keeps its answer once it ends, unless the
/// process ends first, so a run that goes on without it waits for it before it leaves.
#[derive(Debug)]
pub struct PendingCheck {
    /// Where the check's thread sends its answer once it has kept it.
    answered: Receiver<CheckAnswer>,
}

impl PendingCheck {
    /// Waits up to `limit` for the check to end: whether it has, and so has kept its answer.
    pub fn finish_within(&self, limit: Duration) -> bool {
        !matches!(
            self.answered.recv_timeout(limit),
            Err(RecvTimeoutError::Timeout)
        )
    }
}

/// Runs the update check on a detached thread named `update-check` and gives its answer, or
/// `Late` once `wait` has passed with the check still under way, which then goes on and keeps
/// what it finds for as long as the process lasts.
pub fn bounded_check(session: Arc<Session>, folder: PathBuf, wait: Duration) -> BoundedCheck {
    let log = Arc::clone(session.log());
    let (answered, answer) = mpsc::channel();
    let started = thread::Builder::new()
        .name(CHECK_THREAD.into())
        .spawn(move || {
            let status = session.update_check(Some(&folder), false);
            // The run may have gone on without it; the check has kept its answer all the same.
            let _ = answered.send(answer_of(&status));
        });
    if let Err(error) = started {
        log.line(
            Level::Warn,
            &format!("Automatic update check not started: {error}"),
        );
        return BoundedCheck::over(CheckAnswer::Failed);
    }
    match answer.recv_timeout(wait) {
        Ok(answer) => BoundedCheck::over(answer),
        Err(RecvTimeoutError::Timeout) => {
            log.line(
                Level::Info,
                &format!(
                    "Automatic update check: no answer within {wait:?}; it goes on and keeps \
                     its answer"
                ),
            );
            BoundedCheck {
                answer: CheckAnswer::Late,
                pending: Some(PendingCheck { answered: answer }),
            }
        }
        Err(RecvTimeoutError::Disconnected) => BoundedCheck::over(CheckAnswer::Failed),
    }
}

/// What a check's status means to an automatic run: its release offer, else a failure when it
/// carries an error, else nothing to apply. This launcher file's runtime, another launcher file
/// and an older launcher's refusal are the window's to show.
fn answer_of(status: &UpdateStatus) -> CheckAnswer {
    match &status.offer {
        UpdateOffer::Release { version, .. } => Version::parse(version)
            .map_or(CheckAnswer::Failed, |version| CheckAnswer::Release {
                version,
            }),
        _ if status.error.is_some() => CheckAnswer::Failed,
        _ => CheckAnswer::Nothing,
    }
}

#[cfg(test)]
mod tests {
    use gdl_install::{ExpansionRecovery, Recovered, RecoveryOutcome, UpdateRecovery};
    use gdl_release::ReleaseError;
    use serde_json::Map;

    use super::*;
    use crate::error::{LauncherError, SessionError};
    use crate::view::recovery::RecoveredView;

    /// The release the checks in these tests offer.
    const RELEASE: &str = "1.0.1";
    /// Where the jobs in these tests ran.
    const FOLDER: &str = "/synthetic/Gauntlet Dark Legacy";
    /// Every mode a folder can be opened in.
    const MODES: [Mode; 7] = [
        Mode::Install,
        Mode::Update,
        Mode::OlderLauncher,
        Mode::Launch,
        Mode::Recover,
        Mode::Invalid,
        Mode::OtherInstallerFolder,
    ];
    /// How every job can end.
    const OUTCOMES: [Outcome; 3] = [Outcome::Succeeded, Outcome::Cancelled, Outcome::Failed];
    /// What every job can leave of an installation.
    const CHANGES: [ChangesView; 4] = [
        ChangesView::None,
        ChangesView::RolledBack,
        ChangesView::Kept,
        ChangesView::Committed,
    ];

    fn now() -> SystemTime {
        UNIX_EPOCH + Duration::from_secs(1_700_000_000)
    }

    fn release() -> Version {
        Version::parse(RELEASE).unwrap()
    }

    fn held(version: &str, at: SystemTime) -> HeldUpdate {
        HeldUpdate::new(&Version::parse(version).unwrap(), at)
    }

    fn held_at(at: &str) -> HeldUpdate {
        HeldUpdate {
            version: RELEASE.into(),
            at: at.into(),
            other: Map::new(),
        }
    }

    fn seconds(count: u64) -> Duration {
        Duration::from_secs(count)
    }

    #[test]
    fn course_is_the_table() {
        let skew = seconds(MAX_CLOCK_SKEW);
        // Each hold, and whether it holds the offered release back at `now()`.
        let holds = [
            (None, false),
            (Some(held(RELEASE, now())), true),
            (
                Some(held(RELEASE, now() - AUTO_UPDATE_RETRY + seconds(1))),
                true,
            ),
            // The bound: a hold as old as the retry is tried again.
            (Some(held(RELEASE, now() - AUTO_UPDATE_RETRY)), false),
            (Some(held(RELEASE, now() - AUTO_UPDATE_RETRY * 30)), false),
            (Some(held(RELEASE, now() + skew)), true),
            // A hold further ahead than a clock's skew was made under a clock set wrong.
            (Some(held(RELEASE, now() + skew + seconds(1))), false),
            (Some(held("1.0.0", now())), false),
            (Some(held("1.0.2", now())), false),
            // The same version of another build is another release.
            (Some(held("1.0.1+build.2", now())), false),
            (Some(held_at("2023-11-14 22:13:20Z")), false),
            (Some(held_at("2023-11-14T22:13:20")), false),
            (Some(held_at("yesterday")), false),
            (Some(held_at("")), false),
        ];
        let answers = [
            CheckAnswer::Release { version: release() },
            CheckAnswer::Nothing,
            CheckAnswer::Failed,
            CheckAnswer::Late,
        ];
        for mode in MODES {
            for automatic_updates in [true, false] {
                for answer in &answers {
                    for (held, holds) in &holds {
                        let expected = match mode {
                            Mode::Recover | Mode::Invalid => AutomaticCourse::OpenWindow,
                            Mode::Launch | Mode::Update
                                if automatic_updates
                                    && matches!(answer, CheckAnswer::Release { .. })
                                    && !holds =>
                            {
                                AutomaticCourse::Update { version: release() }
                            }
                            _ => AutomaticCourse::Play,
                        };
                        let inputs = AutomaticInputs {
                            mode,
                            automatic_updates,
                            answer: answer.clone(),
                            held: held.as_ref(),
                            now: now(),
                        };
                        assert_eq!(course(&inputs), expected, "{inputs:?}");
                    }
                }
            }
        }
    }

    #[test]
    fn a_hold_is_kept_to_the_second_and_a_time_at_the_clocks_ends_holds_nothing() {
        let version = release();
        let hold = held(RELEASE, now());
        let after = |elapsed: Duration| holds_back(&hold, &version, now() + elapsed);
        assert!(after(Duration::ZERO));
        assert!(after(AUTO_UPDATE_RETRY - Duration::from_millis(1)));
        assert!(!after(AUTO_UPDATE_RETRY));
        let before = |early: Duration| holds_back(&hold, &version, now() - early);
        assert!(before(seconds(MAX_CLOCK_SKEW)));
        assert!(!before(seconds(MAX_CLOCK_SKEW) + Duration::from_millis(1)));
        // A clock before the epoch, or past the last second a time is written for, decides
        // without failing.
        assert!(!holds_back(&hold, &version, UNIX_EPOCH - seconds(1)));
        assert!(!holds_back(
            &hold,
            &version,
            UNIX_EPOCH + seconds(400_000_000_000)
        ));
        // A time is read as the launcher writes one, and nothing else holds a release back.
        for at in [
            "2023-11-14T22:13:20z",
            "2023-11-14T22:13:20Z ",
            "+023-11-14T22:13:20Z",
            "2023-13-14T22:13:20Z",
            "2023-11-14T25:13:20Z",
        ] {
            assert!(!holds_back(&held_at(at), &version, now()), "{at}");
        }
        assert!(holds_back(&held_at(&utc_text(now())), &version, now()));
    }

    fn nothing_recovered() -> Box<RecoveredView> {
        Box::new(RecoveredView::from(&Recovered {
            install: RecoveryOutcome::Nothing,
            update: UpdateRecovery::Nothing,
            n64: ExpansionRecovery::Nothing,
            dreamcast: ExpansionRecovery::Nothing,
            swept: Vec::new(),
            left: Vec::new(),
        }))
    }

    /// One result of every kind, each with a hand-over flag in both of its states.
    fn results() -> Vec<JobResult> {
        let mut results = vec![JobResult::Installed {
            folder: FOLDER.into(),
            version: RELEASE.into(),
            notices: Vec::new(),
        }];
        for hand_over in [false, true] {
            let mut updated = crate::view::update::tests::updated();
            let mut current = crate::view::update::tests::already_current();
            for result in [&mut updated, &mut current] {
                if let JobResult::Updated {
                    hand_over: flag, ..
                }
                | JobResult::AlreadyCurrent {
                    hand_over: flag, ..
                } = result
                {
                    *flag = hand_over;
                }
            }
            results.extend([
                updated,
                current,
                JobResult::Recovered {
                    folder: FOLDER.into(),
                    recovered: nothing_recovered(),
                    hand_over,
                },
            ]);
        }
        results.extend(crate::view::expansion::tests::results());
        results
    }

    /// What follows each end, with every kind of result named.
    fn expected(
        outcome: Outcome,
        changes: ChangesView,
        result: Option<&JobResult>,
    ) -> AfterAutomaticJob {
        let (update, hand_over) = match result {
            None => (Some(false), false),
            Some(JobResult::Updated { hand_over, .. })
            | Some(JobResult::AlreadyCurrent { hand_over, .. }) => (Some(true), *hand_over),
            Some(JobResult::Recovered { hand_over, .. }) => (Some(false), *hand_over),
            Some(
                JobResult::Installed { .. }
                | JobResult::ExpansionInstalled { .. }
                | JobResult::ExpansionRemoved { .. }
                | JobResult::ExpansionSwitched { .. }
                | JobResult::ExpansionChecked { .. }
                | JobResult::ExpansionRecorded { .. },
            ) => (None, false),
        };
        if changes == ChangesView::Kept {
            AfterAutomaticJob::Keep
        } else if hand_over {
            AfterAutomaticJob::HandOver
        } else {
            match (outcome, update) {
                (Outcome::Succeeded, Some(true)) => AfterAutomaticJob::Play { hold: None },
                (Outcome::Failed | Outcome::Cancelled, Some(false)) => AfterAutomaticJob::Play {
                    hold: Some(release()),
                },
                _ => AfterAutomaticJob::Keep,
            }
        }
    }

    #[test]
    fn after_job_is_the_table() {
        let results = results();
        assert_eq!(results.len(), 12);
        let version = release();
        for outcome in OUTCOMES {
            for changes in CHANGES {
                for result in [None].into_iter().chain(results.iter().map(Some)) {
                    let finished = JobFinished {
                        release: &version,
                        outcome,
                        changes,
                        result,
                    };
                    assert_eq!(
                        after_job(&finished),
                        expected(outcome, changes, result),
                        "{finished:?}"
                    );
                }
            }
        }
        // The ends an automatic update meets, spelt out.
        let end = |outcome, changes, result: Option<&JobResult>| {
            after_job(&JobFinished {
                release: &version,
                outcome,
                changes,
                result,
            })
        };
        let updated = crate::view::update::tests::updated();
        let current = crate::view::update::tests::already_current();
        let held = AfterAutomaticJob::Play {
            hold: Some(release()),
        };
        assert_eq!(
            end(Outcome::Succeeded, ChangesView::Committed, Some(&updated)),
            AfterAutomaticJob::HandOver
        );
        assert_eq!(
            end(Outcome::Succeeded, ChangesView::None, Some(&current)),
            AfterAutomaticJob::Play { hold: None }
        );
        assert_eq!(end(Outcome::Failed, ChangesView::None, None), held);
        assert_eq!(end(Outcome::Failed, ChangesView::RolledBack, None), held);
        assert_eq!(end(Outcome::Cancelled, ChangesView::None, None), held);
        assert_eq!(end(Outcome::Cancelled, ChangesView::RolledBack, None), held);
        assert_eq!(
            end(Outcome::Failed, ChangesView::Kept, None),
            AfterAutomaticJob::Keep
        );
    }

    #[test]
    fn a_finished_event_is_the_jobs_end_and_no_other_is() {
        let version = release();
        let result = crate::view::update::tests::already_current();
        let event = JobEvent::Finished {
            outcome: Outcome::Cancelled,
            changes: ChangesView::RolledBack,
            result: Some(result.clone()),
            error: None,
        };
        let finished = JobFinished::of(&version, &event).unwrap();
        assert_eq!(finished.release, &version);
        assert_eq!(finished.outcome, Outcome::Cancelled);
        assert_eq!(finished.changes, ChangesView::RolledBack);
        assert_eq!(finished.result, Some(&result));
        assert!(JobFinished::of(&version, &JobEvent::Resumed).is_none());
    }

    #[test]
    fn a_checks_status_is_its_answer() {
        let status = |offer: &UpdateOffer, error: Option<LauncherError>| UpdateStatus {
            folder: Some(FOLDER.into()),
            installed: Some("1.0.0-beta".into()),
            running: "1.0.0-beta".into(),
            offer: offer.clone(),
            checked_at: None,
            kept: false,
            rate_limited_until: None,
            error,
        };
        let release_of = |version: &str| UpdateOffer::Release {
            version: version.into(),
            tag: format!("v{version}"),
            download_bytes: 32,
            date: None,
        };
        let refused = || Some(LauncherError::session(&SessionError::NoRuntime));
        let limited = || {
            Some(LauncherError::release(&ReleaseError::RateLimited {
                reset_at: Some(1_700_000_060),
            }))
        };
        let bundled = UpdateOffer::Bundled {
            version: RELEASE.into(),
        };
        let offered = UpdateOffer::Offered {
            version: RELEASE.into(),
            path: "/synthetic/GauntletDarkLegacy-Launcher".into(),
        };
        let older = UpdateOffer::OlderLauncher {
            installed: "1.0.2".into(),
        };
        let cases = [
            (
                release_of(RELEASE),
                None,
                CheckAnswer::Release { version: release() },
            ),
            (release_of("not a version"), None, CheckAnswer::Failed),
            (UpdateOffer::None, None, CheckAnswer::Nothing),
            (UpdateOffer::None, refused(), CheckAnswer::Failed),
            (UpdateOffer::None, limited(), CheckAnswer::Failed),
            (bundled.clone(), None, CheckAnswer::Nothing),
            (bundled, limited(), CheckAnswer::Failed),
            (offered, None, CheckAnswer::Nothing),
            (older, None, CheckAnswer::Nothing),
        ];
        for (offer, error, answer) in cases {
            assert_eq!(answer_of(&status(&offer, error)), answer, "{offer:?}");
        }
    }

    #[cfg(feature = "test-hooks")]
    mod bounded {
        use std::fs;
        use std::path::Path;

        use gdl_fixtures::{
            GAMECUBE_FIXTURE_FINGERPRINTS, InstallFixture, LoopbackServer, ReleaseRow, Reply,
            RuntimeFiles,
        };
        use gdl_install::DiscTrust;
        use gdl_release::{Answer, FeedConfig, Platform, REPOSITORY, UpdateCheck};
        use serde_json::{Value, json};

        use super::*;
        use crate::prefs::PREFS_FILE;
        use crate::session::{SessionEnv, StartHint};
        use crate::window_args::WindowArgs;

        /// The installation's release and the launcher's.
        const VERSION: &str = "1.0.0-beta";
        /// Long enough for an answer the server gives at once; only one held back reaches it.
        const ANSWER_WAIT: Duration = Duration::from_secs(10);
        /// Short, since the answer it waits for is held back until it has passed.
        const LATE_WAIT: Duration = Duration::from_millis(100);

        fn platform() -> Platform {
            Platform::of_this_build().expect("the launcher checks run on supported platforms")
        }

        fn target() -> String {
            format!("/repos/{REPOSITORY}/releases?per_page=100&page=1")
        }

        fn session(root: &Path, server: &LoopbackServer) -> Arc<Session> {
            let env = SessionEnv {
                running: Version::parse(VERSION).unwrap(),
                commit: None,
                features: &["test-hooks"],
                platform: Some(platform()),
                web_engine: None,
                web_engine_defaults: Vec::new(),
                own: Ok(None),
                own_path: None,
                home: root.join("home"),
                config_dir: root.join("config"),
                local_data_dir: root.join("local"),
                environment: Vec::new(),
                feed: FeedConfig::loopback(&server.base(), VERSION).unwrap(),
                now,
                disc_trust: DiscTrust::parse(GAMECUBE_FIXTURE_FINGERPRINTS).unwrap(),
            };
            Arc::new(Session::new(env, &WindowArgs::default(), StartHint::None))
        }

        fn installation(root: &Path) -> PathBuf {
            let runtime = RuntimeFiles::standard(platform().as_str(), VERSION);
            InstallFixture::write(&root.join("install"), runtime)
                .unwrap()
                .root
        }

        fn kept_check(root: &Path) -> Option<UpdateCheck> {
            let bytes = fs::read(root.join("config").join(PREFS_FILE)).ok()?;
            let prefs: Value = serde_json::from_slice(&bytes).unwrap();
            UpdateCheck::from_value(&prefs["updateCheck"])
        }

        #[test]
        fn a_late_check_still_keeps_its_answer() {
            let dir = tempfile::tempdir().unwrap();
            let folder = installation(dir.path());
            let server = LoopbackServer::start().unwrap();
            server.route(&target(), Reply::ok(b"[]".to_vec()).held_at(1));
            let first = session(dir.path(), &server);
            let checked = bounded_check(Arc::clone(&first), folder.clone(), LATE_WAIT);
            assert_eq!(checked.answer, CheckAnswer::Late);
            let pending = checked.pending.expect("a late check goes on");
            assert!(
                first
                    .log()
                    .tail(20)
                    .iter()
                    .any(|line| line.contains("no answer within"))
            );
            // The check is still at the feed, holding the session's kept answer while it waits.
            assert!(server.wait_for_hold(ANSWER_WAIT));
            assert!(kept_check(dir.path()).is_none());
            // A run waiting for it gives up at its limit while it is held there, and finds it
            // ended, its answer kept, once it is let go.
            assert!(!pending.finish_within(LATE_WAIT));
            server.release();
            assert!(pending.finish_within(ANSWER_WAIT));
            assert_eq!(kept_check(dir.path()).unwrap().answer, Answer::UpToDate);
            // A check asked now answers from what it kept.
            let status = first.update_check(Some(&folder), false);
            assert!(status.kept && status.error.is_none());
            assert_eq!(status.offer, UpdateOffer::None);
            assert_eq!(server.requests().len(), 1);
            let kept = kept_check(dir.path()).unwrap();
            assert_eq!(kept.answer, Answer::UpToDate);
            // So does the next start's, without asking the feed again.
            let next = session(dir.path(), &server);
            let status = next.update_check(Some(&folder), false);
            assert!(status.kept && status.error.is_none());
            assert_eq!(server.requests().len(), 1);
        }

        #[test]
        fn an_answer_within_the_bound_is_the_checks_own() {
            let dir = tempfile::tempdir().unwrap();
            let folder = installation(dir.path());

            let server = LoopbackServer::start().unwrap();
            server.route(&target(), Reply::ok(b"[]".to_vec()));
            let config = dir.path().join("nothing");
            let checked = bounded_check(session(&config, &server), folder.clone(), ANSWER_WAIT);
            assert_eq!(checked.answer, CheckAnswer::Nothing);
            assert!(checked.pending.is_none());
            assert_eq!(server.requests().len(), 1);
            // The next start's check answers from the hour's kept answer, asking the feed nothing.
            let checked = bounded_check(session(&config, &server), folder.clone(), ANSWER_WAIT);
            assert_eq!(checked.answer, CheckAnswer::Nothing);
            assert_eq!(server.requests().len(), 1);

            let row = ReleaseRow::new_line(
                &server.base(),
                RELEASE,
                platform().as_str(),
                b"synthetic launcher",
                Some(b"synthetic signature"),
            );
            server.route(
                &target(),
                Reply::ok(serde_json::to_vec(&json!([row.to_json()])).unwrap()),
            );
            let config = dir.path().join("release");
            let checked = bounded_check(session(&config, &server), folder.clone(), ANSWER_WAIT);
            assert_eq!(checked.answer, CheckAnswer::Release { version: release() });
            assert_eq!(server.requests().len(), 2);

            let offline = session(&dir.path().join("offline"), &server);
            drop(server);
            assert_eq!(
                bounded_check(offline, folder, ANSWER_WAIT).answer,
                CheckAnswer::Failed
            );
        }
    }
}
