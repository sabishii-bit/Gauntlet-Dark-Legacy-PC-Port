//! Handle the install destination and the separate parent for campaign storage.

use super::*;

#[tauri::command]
pub(super) async fn pick_folder<R: Runtime>(
    _window: WebviewWindow<R>,
    s: State<'_, Services>,
) -> Result<Option<InstallStatus>, LauncherError> {
    s.allow("pick_folder")?;
    let dialogs = s.dialogs.clone();
    off_thread(&s.session, move |s| {
        let Some(chosen) = dialogs.pick_folder(Purpose::InstallDestination) else {
            return Ok(None);
        };
        let chosen = native_path(&chosen)?;
        s.given(chosen.as_path());
        s.install_inspect(chosen.as_path()).map(Some)
    })
    .await?
}

#[tauri::command]
pub(super) async fn pick_mod_folder<R: Runtime>(
    _window: WebviewWindow<R>,
    s: State<'_, Services>,
) -> Result<Option<String>, LauncherError> {
    s.allow("pick_mod_folder")?;
    let dialogs = s.dialogs.clone();
    let selected = s.mod_folder.clone();
    off_thread(&s.session, move |_| {
        let Some(chosen) = dialogs.pick_mod_folder() else {
            return Ok(None);
        };
        let chosen = native_path(&chosen)?;
        let path = chosen.as_path();
        #[cfg(windows)]
        if !gdl_files::on_fixed_drive(path) {
            return Err(problem(SessionError::PathRefused {
                given: path.to_string_lossy().into_owned().into_boxed_str(),
            }));
        }
        *lock(&selected) = Some(path.to_owned());
        Ok(Some(path.to_string_lossy().into_owned()))
    })
    .await?
}

#[tauri::command]
pub(super) async fn set_mod_folder(
    s: State<'_, Services>,
    folder: String,
    chosen: Option<String>,
) -> Result<(), LauncherError> {
    s.allow("set_mod_folder")?;
    let destination = path(&folder)?;
    let selected = s.mod_folder.clone();
    off_thread(&s.session, move |session| {
        let mut choice = lock(&selected);
        let parent = chosen.as_deref().map(path).transpose()?;
        let parent = parent.as_ref().map(PathArg::as_path);
        if parent.is_some() && parent != choice.as_deref() {
            return Err(problem(SessionError::NotOffered));
        }
        session.set_mod_folder(destination.as_path(), parent)?;
        *choice = None;
        Ok(())
    })
    .await?
}
