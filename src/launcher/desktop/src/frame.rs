//! What the page may do to its own frameless window: minimise it, ask it to close, or move it.

use std::io;

use gdl_session::error::LauncherError;
use tauri::{Runtime, WebviewWindow};

/// What the page may ask of its own window: be minimised, closed through its close request, or moved
/// while the pointer is held.
pub(crate) trait Frame: Send + Sync {
    fn minimize(&self) -> Result<(), LauncherError>;
    fn close(&self) -> Result<(), LauncherError>;
    fn drag(&self) -> Result<(), LauncherError>;
}

/// The window a page command came from.
pub(crate) struct WindowFrame<R: Runtime>(WebviewWindow<R>);

impl<R: Runtime> WindowFrame<R> {
    pub(crate) fn new(window: WebviewWindow<R>) -> Self {
        Self(window)
    }
}

fn native(error: tauri::Error) -> LauncherError {
    LauncherError::io(&io::Error::other(error))
}

impl<R: Runtime> Frame for WindowFrame<R> {
    fn minimize(&self) -> Result<(), LauncherError> {
        self.0.minimize().map_err(native)
    }

    /// Asks to close, so that a running job is stopped first and the window closes once it ends.
    fn close(&self) -> Result<(), LauncherError> {
        self.0.close().map_err(native)
    }

    /// Hands the held pointer to the system, which moves the window until it is let go.
    fn drag(&self) -> Result<(), LauncherError> {
        self.0.start_dragging().map_err(native)
    }
}

#[cfg(test)]
mod tests {
    /// The frame's own source, without this test module.
    fn production() -> &'static str {
        include_str!("frame.rs")
            .split_once("\nmod tests {")
            .expect("frame.rs ends with its tests")
            .0
    }

    /// The body of the frame's method `name`, whitespace removed.
    fn body(source: &str, name: &str) -> String {
        let flat: String = source.split_whitespace().collect();
        let start = flat
            .find(&format!("fn{name}(&self)->Result<(),LauncherError>{{"))
            .unwrap_or_else(|| panic!("the frame has no {name}"));
        let end = flat[start..].find('}').expect("the method's end") + start;
        flat[start..end].to_owned()
    }

    #[test]
    fn each_frame_command_asks_the_window_for_its_own() {
        // Each method asks the window for what it names, and a refusal is the window's.
        let source = production();
        for (name, call) in [
            ("minimize", "self.0.minimize().map_err(native)"),
            ("close", "self.0.close().map_err(native)"),
            ("drag", "self.0.start_dragging().map_err(native)"),
        ] {
            assert!(
                body(source, name).ends_with(call),
                "{name} asks the window for another command"
            );
        }
        let swapped = source
            .replacen("self.0.minimize()", "self.0.SWAP()", 1)
            .replacen("self.0.close()", "self.0.minimize()", 1)
            .replacen("self.0.SWAP()", "self.0.close()", 1);
        assert!(!body(&swapped, "minimize").ends_with("self.0.minimize().map_err(native)"));
        let refusal = super::native(tauri::Error::WindowNotFound);
        assert_eq!(refusal.code, "io.failed");
        assert!(
            refusal
                .detail
                .contains(&tauri::Error::WindowNotFound.to_string()),
            "{}",
            refusal.detail
        );
    }

    #[test]
    fn the_frame_closes_through_the_close_request() {
        // Closing through the request lets a running job stop first; destroying would cut it off.
        let source = production();
        assert_eq!(source.matches(".close()").count(), 1);
        assert_eq!(source.matches(".minimize()").count(), 1);
        assert_eq!(source.matches(".start_dragging()").count(), 1);
        assert!(!source.contains(".destroy("));
        for refused in [
            ".maximize(",
            ".unmaximize(",
            ".toggle_maximize(",
            ".set_size(",
            ".hide(",
        ] {
            assert!(
                !source.contains(refused),
                "the frame must not call {refused}"
            );
        }
    }
}
