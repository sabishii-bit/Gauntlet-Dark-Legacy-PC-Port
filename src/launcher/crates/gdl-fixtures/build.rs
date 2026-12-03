//! Builds the small test program separately so it cannot enter a crate's test harness.
#![forbid(unsafe_code)]

use std::env;
use std::path::PathBuf;
use std::process::Command;

/// The creation flag that keeps the compiler from opening a console on Windows.
#[cfg(windows)]
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

fn main() {
    let source = PathBuf::from("src/stand_in/main.rs");
    for input in [
        &source,
        &PathBuf::from("src/stand_in/protocol.rs"),
        &PathBuf::from("src/stand_in/platform.rs"),
    ] {
        println!("cargo:rerun-if-changed={}", input.display());
    }
    let target = env::var_os("TARGET").expect("Cargo supplies the target");
    let output = PathBuf::from(env::var_os("OUT_DIR").expect("Cargo supplies an output folder"))
        .join("gdl-stand-in.exe");
    let mut command = Command::new(env::var_os("RUSTC").expect("Cargo supplies rustc"));
    command
        .args([
            "--edition=2024",
            "-Dwarnings",
            "--crate-name",
            "gdl_stand_in",
            "--target",
        ])
        .arg(target)
        .arg(&source)
        .arg("-o")
        .arg(&output);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(CREATE_NO_WINDOW);
    }
    let status = command.status().expect("the fixture compiler starts");
    assert!(status.success(), "the fixture compiler ended with {status}");
    println!("cargo:rustc-env=GDL_STAND_IN_PROGRAM={}", output.display());
}
