//! The Legends expansions in an installation the launcher made, installed from the player's own
//! dumps. Under each expansion's folder the launcher owns only the expansion's tree, on or off,
//! and the tree's receipt beside it, and leaves every other name there as it stands.

mod journal;
mod look;
mod names;
mod receipt;
mod status;

pub use journal::{ExpansionChange, ExpansionPhase};
pub use names::{
    DREAMCAST_JOURNAL, DREAMCAST_RETIRED_PREFIX, DREAMCAST_STAGING_PREFIX, EXPANSION_RECEIPT,
    EXTRACTED, EXTRACTED_OFF, N64_JOURNAL, N64_RETIRED_PREFIX, N64_STAGING_PREFIX, OWNED_NAMES,
    TreeName, journal_name, retired_prefix, staging_prefix,
};
pub use receipt::{
    CartridgeSource, DiscSource, EXPANSION_LAYOUT, EXPANSION_RECEIPT_SCHEMA, ExpansionReceipt,
    ExpansionSource, MAX_EXPANSION_RECEIPT_LEN, MAX_SOURCE_TRACKS, NewerPart, ReceiptProblem,
    ReceiptRead, VerifiedBy,
};
pub use status::{ExpansionState, ExpansionStatus, StatusReason, status};
