//! The system dialogs the launcher shows when its window cannot open, and the process token or
//! user that decides whether the window may start. Only its `platform` module may call the OS
//! directly.
#![deny(unsafe_code)]

pub mod dialog;
pub mod linux_dialogs;
pub mod message;
#[allow(unsafe_code)]
mod platform;
pub mod privilege;
#[cfg(windows)]
pub mod windows_dialogs;
pub mod words;

pub use dialog::{
    ChainOutcome, DialogChain, DialogStrategy, NativeAnswer, Presentation, Shown, TerminalStrategy,
    ToolFailure, show, show_in, show_with,
};
pub use message::{EntryReason, Labels, MessageBuilder, NativeMessage};
pub use words::{NATIVE_KEYS, Words, fill};
