#![allow(unsafe_code)]

use std::ffi::OsString;
use std::fs;
use std::io;
use std::path::Path;

use gdl_session::web_engine_env::{self, Assignment};

pub(super) const OWN_THREADS: &str = "/proc/self/task";

pub(crate) fn apply_web_engine_defaults(
    environment: &[(OsString, OsString)],
) -> io::Result<Vec<Assignment>> {
    let nvidia = web_engine_env::nvidia_present(Path::new(web_engine_env::SYSFS));
    let defaults = web_engine_env::defaults(environment, nvidia, crate::host::bundled());
    set_web_engine_defaults(&defaults)?;
    Ok(defaults)
}

fn set_web_engine_defaults(defaults: &[Assignment]) -> io::Result<()> {
    set_when_alone(
        defaults,
        || threads(Path::new(OWN_THREADS)),
        |name, value| unsafe { std::env::set_var(name, value) },
    )
}

pub(super) fn set_when_alone<N, V>(
    changes: &[(N, V)],
    count_threads: impl FnOnce() -> io::Result<usize>,
    mut set: impl FnMut(&N, &V),
) -> io::Result<()> {
    if changes.is_empty() {
        return Ok(());
    }
    let threads = count_threads()?;
    if threads != 1 {
        return Err(io::Error::other(format!("{threads} threads run")));
    }
    for (name, value) in changes {
        set(name, value);
    }
    Ok(())
}

pub(super) fn threads(tasks: &Path) -> io::Result<usize> {
    Ok(fs::read_dir(tasks)?.count())
}

#[cfg(test)]
mod tests {
    use std::sync::mpsc;
    use std::thread;

    use gdl_session::web_engine_env::{DMABUF_RENDERER_VARIABLE, EXPLICIT_SYNC_VARIABLE};

    use super::*;

    const NEVER_SET: &str = "GDL_TEST_WEB_ENGINE_DEFAULT_NEVER_SET";

    #[test]
    fn threads_are_the_entries_of_the_task_folder() {
        let tasks = tempfile::tempdir().unwrap();
        assert_eq!(threads(tasks.path()).unwrap(), 0);
        for task in ["4242", "4243", "4244"] {
            fs::create_dir(tasks.path().join(task)).unwrap();
        }
        assert_eq!(threads(tasks.path()).unwrap(), 3);
        assert!(threads(&tasks.path().join("absent")).is_err());
    }

    #[test]
    fn no_default_is_set_while_another_thread_runs() {
        let (finish, finished) = mpsc::channel::<()>();
        let other = thread::spawn(move || finished.recv());
        assert!(threads(Path::new(OWN_THREADS)).unwrap() > 1);
        let refused = set_web_engine_defaults(&[(NEVER_SET, "1")]);
        finish.send(()).unwrap();
        other.join().unwrap().unwrap();
        assert!(refused.unwrap_err().to_string().ends_with(" threads run"));
        assert!(std::env::var_os(NEVER_SET).is_none());
    }

    #[test]
    fn nothing_to_set_needs_no_thread_count() {
        assert!(set_web_engine_defaults(&[]).is_ok());
        let unasked = set_when_alone::<&str, &str>(
            &[],
            || panic!("the threads were counted"),
            |name, _| panic!("{name} was set"),
        );
        assert!(unasked.is_ok());
    }

    #[test]
    fn a_lone_thread_sets_every_default_in_order() {
        let wayland = [("WAYLAND_DISPLAY".into(), "wayland-0".into())];
        let both = [
            (EXPLICIT_SYNC_VARIABLE, "1"),
            (DMABUF_RENDERER_VARIABLE, "1"),
        ];
        for (defaults, expected) in [
            (
                web_engine_env::defaults(&wayland, true, false),
                vec![(EXPLICIT_SYNC_VARIABLE, "1")],
            ),
            (
                web_engine_env::defaults(&[], true, false),
                vec![(DMABUF_RENDERER_VARIABLE, "1")],
            ),
            (both.to_vec(), both.to_vec()),
        ] {
            let mut set = Vec::new();
            set_when_alone(&defaults, || Ok(1), |name, value| set.push((*name, *value))).unwrap();
            assert_eq!(set, expected);
        }
    }

    #[test]
    fn no_default_is_set_unless_exactly_one_thread_runs() {
        for count in [0, 2, 3] {
            let mut set = Vec::new();
            let refused = set_when_alone(
                &[(DMABUF_RENDERER_VARIABLE, "1")],
                || Ok(count),
                |name, value| set.push((*name, *value)),
            );
            assert_eq!(
                refused.unwrap_err().to_string(),
                format!("{count} threads run")
            );
            assert!(set.is_empty());
        }
        let mut set = Vec::new();
        let uncounted = set_when_alone(
            &[(DMABUF_RENDERER_VARIABLE, "1")],
            || Err(io::Error::other("no task folder")),
            |name, value| set.push((*name, *value)),
        );
        assert_eq!(uncounted.unwrap_err().to_string(), "no task folder");
        assert!(set.is_empty());
    }

    #[test]
    fn this_machines_defaults_leave_a_test_process_unchanged() {
        let choices = || {
            web_engine_env::PLAYER_CHOICES
                .map(std::env::var_os)
                .to_vec()
        };
        let before = choices();
        let unchosen: Vec<(OsString, OsString)> = std::env::vars_os()
            .filter(|(name, _)| {
                !web_engine_env::PLAYER_CHOICES
                    .iter()
                    .any(|choice| name == choice)
            })
            .collect();
        let nvidia = web_engine_env::nvidia_present(Path::new(web_engine_env::SYSFS));
        match apply_web_engine_defaults(&unchosen) {
            Ok(applied) => assert!(applied.is_empty() && !nvidia),
            Err(error) => {
                assert!(nvidia);
                assert!(error.to_string().ends_with(" threads run"));
            }
        }
        assert_eq!(choices(), before);
    }
}
