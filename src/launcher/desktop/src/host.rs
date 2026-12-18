use std::ffi::OsString;
use std::fs::File;
use std::io;
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::sync::OnceLock;

use gdl_native::{EntryReason, MessageBuilder, Presentation, Words};
use gdl_session::bundle_environment::HostEnvironmentMemento;

pub(crate) const BUNDLE_ENVIRONMENT: &str = "bundleEnvironment";
const REFUSED: u8 = 1;

pub(crate) struct AppliedBundle {
    pub(crate) _hold: File,
}

struct HostState {
    memento: HostEnvironmentMemento,
    bundle: Option<AppliedBundle>,
}

static HOST: OnceLock<HostState> = OnceLock::new();

pub(crate) fn prepare() -> io::Result<()> {
    let variables: Vec<(OsString, OsString)> = std::env::vars_os().collect();
    let folder = std::env::current_dir().ok();
    let bundle = crate::platform::apply_bundled_libraries(&variables)?;
    let memento = HostEnvironmentMemento::capture(variables, folder).restored(bundle.is_some());
    let _ = HOST.set(HostState { memento, bundle });
    Ok(())
}

pub(crate) fn refuse(error: &io::Error) -> ExitCode {
    let environment = environment();
    let message = MessageBuilder::for_entry(&EntryReason::WindowFailed {
        rule: BUNDLE_ENVIRONMENT,
    })
    .details(format!("rule={BUNDLE_ENVIRONMENT}\nerror={error}"))
    .build(Words::embedded());
    crate::native_message::show_on_host(
        &message,
        Presentation::Shown,
        crate::native_message::display(&environment),
    );
    ExitCode::from(REFUSED)
}

pub(crate) fn environment() -> Vec<(OsString, OsString)> {
    match HOST.get() {
        Some(state) => state.memento.variables().to_vec(),
        None => std::env::vars_os().collect(),
    }
}

pub(crate) fn working_folder() -> Option<PathBuf> {
    HOST.get()
        .and_then(|state| state.memento.working_folder(Path::is_dir))
}

pub(crate) fn bundled() -> bool {
    HOST.get().is_some_and(|state| state.bundle.is_some())
}

pub(crate) fn starting_folder() -> Option<PathBuf> {
    if bundled() { working_folder() } else { None }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_window_outside_a_bundle_keeps_its_environment_and_folder() {
        prepare().unwrap();
        assert!(!bundled());
        assert_eq!(starting_folder(), None);
        let names: Vec<OsString> = environment().into_iter().map(|(name, _)| name).collect();
        assert!(!names.iter().any(|name| name == "GDL_HOST_LD_LIBRARY_PATH"));
        assert_eq!(
            working_folder(),
            std::env::current_dir()
                .ok()
                .filter(|folder| folder.is_dir())
        );
    }
}
