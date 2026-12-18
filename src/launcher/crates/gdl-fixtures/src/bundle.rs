use serde_json::{Value, json};
use sha2::{Digest, Sha256};

use crate::zip::{RawEntry, RawZip};

pub const BUNDLE_PROGRAM_PATH: &str = "usr/bin/gdl-launcher";
pub const BUNDLE_MANIFEST_NAME: &str = "gdl-window.json";
pub const BUNDLE_LIBRARY_PATH: &str = "usr/lib/libstand-in.so.0";
pub const BUNDLE_SCHEMAS_PATH: &str = "usr/share/glib-2.0/schemas/gschemas.compiled";
const PROGRAM_ATTRIBUTES: u32 = 0o100_755 << 16;
const LINK_ATTRIBUTES: u32 = 0o120_777 << 16;

#[derive(Clone, Debug)]
pub struct BundleEntry {
    pub path: String,
    pub bytes: Vec<u8>,
    pub program: bool,
}

#[derive(Clone, Debug)]
pub struct WindowBundleBuilder {
    pub files: Vec<BundleEntry>,
    pub environment: Vec<(String, String)>,
    pub schema: u32,
}

impl WindowBundleBuilder {
    pub fn new(program: &[u8]) -> WindowBundleBuilder {
        WindowBundleBuilder {
            files: Vec::new(),
            environment: vec![
                ("GTK_DATA_PREFIX".into(), String::new()),
                (
                    "GSETTINGS_SCHEMA_DIR".into(),
                    "usr/share/glib-2.0/schemas".into(),
                ),
            ],
            schema: 1,
        }
        .file(BUNDLE_PROGRAM_PATH, program, true)
        .file(BUNDLE_LIBRARY_PATH, b"a stand-in library", false)
        .file(BUNDLE_SCHEMAS_PATH, b"compiled schemas", false)
    }

    pub fn file(mut self, path: &str, bytes: &[u8], program: bool) -> WindowBundleBuilder {
        self.files.push(BundleEntry {
            path: path.into(),
            bytes: bytes.to_vec(),
            program,
        });
        self
    }

    pub fn manifest(&self) -> Value {
        json!({
            "schema": self.schema,
            "program": BUNDLE_PROGRAM_PATH,
            "workingFolder": "usr",
            "dataFolder": "usr/share",
            "environment": self.environment.iter().map(|(name, path)| json!({
                "name": name,
                "path": path,
            })).collect::<Vec<_>>(),
            "files": self.files.iter().map(|file| json!({
                "path": file.path,
                "size": file.bytes.len(),
                "sha256": hex(&Sha256::digest(&file.bytes)),
                "program": file.program,
            })).collect::<Vec<_>>(),
        })
    }

    pub fn manifest_bytes(&self) -> Vec<u8> {
        serde_json::to_vec_pretty(&self.manifest()).expect("a manifest is JSON")
    }

    pub fn entries(&self) -> Vec<RawEntry> {
        self.files
            .iter()
            .map(|file| RawEntry {
                external_attributes: if file.program {
                    PROGRAM_ATTRIBUTES
                } else {
                    RawEntry::stored(&file.path, &[]).external_attributes
                },
                ..RawEntry::deflated(&file.path, &file.bytes)
            })
            .collect()
    }

    pub fn zip(&self) -> Vec<u8> {
        WindowBundleBuilder::zip_with(&self.manifest_bytes(), self.entries())
    }

    pub fn zip_with(manifest: &[u8], mut entries: Vec<RawEntry>) -> Vec<u8> {
        entries.insert(0, RawEntry::deflated(BUNDLE_MANIFEST_NAME, manifest));
        RawZip {
            entries,
            ..RawZip::default()
        }
        .to_bytes()
    }

    pub fn link_entry(path: &str, target: &str) -> RawEntry {
        RawEntry {
            external_attributes: LINK_ATTRIBUTES,
            ..RawEntry::stored(path, target.as_bytes())
        }
    }
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}
