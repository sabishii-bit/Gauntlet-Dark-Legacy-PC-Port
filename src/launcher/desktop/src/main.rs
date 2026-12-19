//! The launcher's window. Only its `platform` module may call the OS directly.
#![deny(unsafe_code)]
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

#[cfg(test)]
#[path = "../front_end_guard.rs"]
mod front_end_guard;

mod automatic;
mod check;
mod commands;
mod dialogs;
mod events;
mod frame;
mod host;
mod lifecycle;
mod native_message;
mod opening;
mod platform;
mod single_instance;
mod startup;
mod strings;
mod window;

#[cfg(test)]
mod ui_checks;

fn main() -> std::process::ExitCode {
    #[cfg(target_os = "linux")]
    if gdl_session::entry_route::is_probe(&std::env::args_os().skip(1).collect::<Vec<_>>()) {
        return std::process::ExitCode::SUCCESS;
    }
    if let Err(error) = host::prepare() {
        return host::refuse(&error);
    }
    startup::run()
}

/// What Tauri builds into the program: its configuration, front end, icons and package
/// information.
fn context<R: tauri::Runtime>() -> tauri::Context<R> {
    let mut context = tauri::generate_context!();
    // Every window needs the same profile and navigation guards, including overridden builds.
    context.config_mut().app.windows.clear();
    context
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
        let version = super::context::<tauri::Wry>()
            .package_info()
            .version
            .to_string();
        assert_eq!(version, env!("GDL_VERSION"));
        if option_env!("TAURI_CONFIG").is_none() {
            let file = include_str!(concat!(env!("CARGO_MANIFEST_DIR"), "/../../../VERSION"));
            assert_eq!(version, file.trim());
        }
    }

    #[test]
    fn the_entry_programs_identifier_is_the_windows_own() {
        let config: serde_json::Value =
            serde_json::from_str(include_str!("../tauri.conf.json")).unwrap();
        assert_eq!(config["identifier"], gdl_install::LAUNCHER_IDENTIFIER);
    }

    #[test]
    fn mains_first_statement_answers_the_probe() {
        let source = include_str!("main.rs");
        let body = source
            .split_once("fn main() -> std::process::ExitCode {")
            .unwrap()
            .1;
        let statements: Vec<_> = body.lines().skip(1).map(str::trim).take(4).collect();
        assert_eq!(
            statements,
            [
                "#[cfg(target_os = \"linux\")]",
                "if gdl_session::entry_route::is_probe(&std::env::args_os().skip(1).collect::<Vec<_>>()) {",
                "return std::process::ExitCode::SUCCESS;",
                "}",
            ]
        );
    }
}
