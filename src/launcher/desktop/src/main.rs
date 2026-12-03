//! The launcher's window. Only its `platform` module may call the OS directly.
#![deny(unsafe_code)]
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

#[cfg(test)]
#[path = "../front_end_guard.rs"]
mod front_end_guard;

fn main() {
    tauri::Builder::default()
        .plugin(tauri_plugin_single_instance::init(|_app, _args, _cwd| {}))
        .plugin(tauri_plugin_dialog::init())
        // Links and folders open from Rust; the page has no opener of its own.
        .plugin(
            tauri_plugin_opener::Builder::new()
                .open_js_links_on_click(false)
                .build(),
        )
        .run(context())
        .expect("the launcher's window could not start");
}

/// What Tauri builds into the program: its configuration, front end, icons and package
/// information.
fn context() -> tauri::Context<tauri::Wry> {
    tauri::generate_context!()
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_manifest_holds_its_four_elements() {
        let manifest = include_str!("../../launcher.manifest")
            .split_whitespace()
            .collect::<Vec<_>>()
            .join(" ");
        assert!(manifest.contains(
            r#"<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">"#
        ));
        for required in [
            concat!(
                "<dependency> <dependentAssembly> ",
                r#"<assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" "#,
                r#"version="6.0.0.0" processorArchitecture="*" "#,
                r#"publicKeyToken="6595b64144ccf1df" language="*" /> "#,
                "</dependentAssembly> </dependency>"
            ),
            concat!(
                r#"<trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"> "#,
                "<security> <requestedPrivileges> ",
                r#"<requestedExecutionLevel level="asInvoker" uiAccess="false" /> "#,
                "</requestedPrivileges> </security> </trustInfo>"
            ),
            concat!(
                r#"<application xmlns="urn:schemas-microsoft-com:asm.v3"> <windowsSettings> "#,
                r#"<dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">"#,
                "PerMonitorV2</dpiAwareness> </windowsSettings> </application>"
            ),
            concat!(
                r#"<compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"> "#,
                r#"<application> <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}" /> "#,
                "</application> </compatibility>"
            ),
        ] {
            assert!(
                manifest.contains(required),
                "missing manifest element: {required}"
            );
        }
        assert!(
            !manifest.contains("<!--"),
            "manifest elements must be active"
        );
        assert!(!manifest.contains("longPathAware"));
    }

    #[test]
    fn the_window_reports_the_version_its_build_gave_it() {
        // Tauri wrote the same version into the program's Windows version resource.
        let version = super::context().package_info().version.to_string();
        assert_eq!(version, env!("GDL_VERSION"));
        if option_env!("TAURI_CONFIG").is_none() {
            let file = include_str!(concat!(env!("CARGO_MANIFEST_DIR"), "/../../../VERSION"));
            assert_eq!(version, file.trim());
        }
    }
}
