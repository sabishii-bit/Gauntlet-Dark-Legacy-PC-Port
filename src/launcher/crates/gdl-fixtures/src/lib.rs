//! Builders of synthetic discs and disc icons, ROMs, GD-ROM sets, Legends maps, payloads, release
//! feeds, a test key's signatures, Linux launcher archives and installations, and the game's
//! stand-in, so the launcher's plain tests run without the player's own dumps or game; and where
//! the trusted machine keeps those dumps, and what was made of them, for the ignored tests that
//! read them.
#![deny(unsafe_code)]

mod bundle;
mod child;
mod feed;
mod folder;
mod gamecube;
mod gdrom;
mod loopback;
mod maps;
mod minisign;
mod n64;
#[cfg(windows)]
#[allow(unsafe_code)]
mod platform;
mod players;
mod program;
mod runtime;
#[path = "stand_in/protocol.rs"]
mod stand_in_protocol;
mod ustar;
mod zip;

pub use bundle::{
    BUNDLE_LIBRARY_PATH, BUNDLE_MANIFEST_NAME, BUNDLE_PROGRAM_PATH, BUNDLE_SCHEMAS_PATH,
    BundleEntry, WindowBundleBuilder,
};
pub use child::TestChild;
pub use feed::{AssetRow, ReleaseRow, page};
#[cfg(unix)]
pub use folder::DeniedAccess;
pub use folder::{
    EntryState, FixtureParts, HeldClosed, InstallFixture, Listed, WritesDenied, backdate,
    deny_writes, folder_names, hold_closed, holds_bind, icon_disc_receipt, link_folder, listed,
    long_root, make_alpha_markers, snapshot, snapshot_outside, symlink_file,
    symlink_file_where_allowed, symlink_folder_where_allowed, tree_entries, tree_listing,
};
#[cfg(windows)]
pub use folder::{deny_new_files, deny_writes_below, make_junction};
pub use gamecube::{
    CISO_HEADER_LEN, FST_AT, FstEntry, GAMECUBE_FIXTURE_FINGERPRINTS, ICON_DATA_AT,
    ICON_DISC_FILES, ICON_STAND_IN, SYNTHETIC_CISO_BLOCK, SYNTHETIC_ISO_LEN, WAR_WAD_AT,
    WAR_WAD_DATA, WAR_WAD_LEN, edited, first_frame_only_tpl, fst, icon_iso, iso_of, iso_with_icon,
    synthetic_ciso, synthetic_iso, tpl,
};
pub use gdrom::{
    BootFields, DiscSet, Edc, RAW_SECTOR, SECTOR, boot_sector, both16, both32, edc, pvd_sector,
    raw_sector, record, sizes_rom,
};
pub use loopback::{LoopbackServer, Reply, Request};
pub use maps::{MAP_OBJECTS_TEXT, MAP_WORLD_TEXT, MapKind, map_at};
pub use minisign::{TEST_KEY_ID, TEST_KEY_SEED, blake2b_512, sign_with_test_key, test_public_key};
pub use n64::{
    BIG_ENDIAN_FIRST_WORD, BUILDER_UNKNOWN_WORD, BuiltRom, OVERLAY_TABLE_OFFSET, OverlaySpec,
    ROM_GAME_CODE_AT, ROM_HEADER_LEN, RomFile, WadOrder, default_rom_files, expansion_rom,
    expansion_rom_files, raw_deflate, reorder, rom, rom_with_overlays, set_game_code, set_word,
    wad,
};
pub use players::{
    PLAYERS_DREAMCAST_DISC_VARIABLE, PLAYERS_DREAMCAST_TREE_VARIABLE,
    PLAYERS_GAMECUBE_IMAGE_VARIABLE, PLAYERS_GAMECUBE_TREE_VARIABLE, PLAYERS_INSTALLATION_VARIABLE,
    PLAYERS_N64_ROM_VARIABLE, PLAYERS_N64_TREE_VARIABLE, players_dreamcast_disc,
    players_dreamcast_tree, players_gamecube_image, players_gamecube_tree, players_installation,
    players_n64_rom, players_n64_tree, repository_root,
};
pub use program::{
    DescriptorFile, FAKE_CERTIFICATE_LEN, STAND_IN_ENVIRONMENT, STAND_IN_ERRORS, STAND_IN_EXIT,
    STAND_IN_FAILED, STAND_IN_HOLD, STAND_IN_HOLD_LIMIT, STAND_IN_HOLD_WAIT, STAND_IN_OUTPUT,
    STAND_IN_PROBE, STAND_IN_PROBE_EXIT, STAND_IN_PROBE_STDERR, STAND_IN_RECORD, STAND_IN_SLEEP,
    SparseFile, StandInAsk, StandInHold, StandInRecord, TRAILER_MAGIC, append_sections,
    append_sections_at, fake_sign, place_stand_in, table_and_trailer, tiny_elf, tiny_pe,
};
pub use runtime::{RuntimeFiles, pretty_json, sha256_hex, unhex};
pub use ustar::{TarEntry, tar_gz};
pub use zip::{RawEntry, RawZip, crc32};
