use std::collections::BTreeSet;
use std::path::Path;

use gdl_media::Sha256Digest;
use serde::Deserialize;

use super::{
    BUNDLE_MANIFEST, MAX_BUNDLE_DEPTH, MAX_BUNDLE_FILE_LEN, MAX_BUNDLE_FILES, MAX_BUNDLE_LEN,
    MAX_COMPONENT_LEN, MAX_MANIFEST_LEN,
};

pub const MANIFEST_SCHEMA: u32 = 1;
pub const BUNDLE_VARIABLES: [&str; 7] = [
    "GTK_DATA_PREFIX",
    "GTK_EXE_PREFIX",
    "GTK_PATH",
    "GTK_IM_MODULE_FILE",
    "GDK_PIXBUF_MODULE_FILE",
    "GIO_MODULE_DIR",
    "GSETTINGS_SCHEMA_DIR",
];

const PATH_SEPARATOR: char = '/';

#[derive(Debug, thiserror::Error)]
#[error("the window bundle's manifest is refused: {0}")]
pub struct ManifestError(pub String);

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BundleFile {
    pub path: String,
    pub size: u64,
    pub sha256: Sha256Digest,
    pub program: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BundleVariable {
    pub name: String,
    pub path: String,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BundleManifest {
    pub program: String,
    pub working_folder: String,
    pub data_folder: String,
    pub environment: Vec<BundleVariable>,
    pub files: Vec<BundleFile>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct ManifestDocument {
    schema: u32,
    program: String,
    working_folder: String,
    data_folder: String,
    environment: Vec<VariableDocument>,
    files: Vec<FileDocument>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct VariableDocument {
    name: String,
    path: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct FileDocument {
    path: String,
    size: u64,
    sha256: String,
    program: bool,
}

fn refused(detail: impl Into<String>) -> ManifestError {
    ManifestError(detail.into())
}

pub fn is_bundle_path(path: &str) -> bool {
    let components: Vec<&str> = path.split(PATH_SEPARATOR).collect();
    !path.is_empty()
        && components.len() <= MAX_BUNDLE_DEPTH
        && components.iter().all(|component| {
            !component.is_empty()
                && *component != "."
                && *component != ".."
                && component.len() <= MAX_COMPONENT_LEN
                && !component.contains(['\\', '\0'])
        })
}

impl BundleManifest {
    pub fn parse(bytes: &[u8]) -> Result<BundleManifest, ManifestError> {
        if bytes.len() as u64 > MAX_MANIFEST_LEN {
            return Err(refused(format!(
                "it holds {} bytes, more than {MAX_MANIFEST_LEN}",
                bytes.len()
            )));
        }
        let document: ManifestDocument =
            serde_json::from_slice(bytes).map_err(|error| refused(error.to_string()))?;
        if document.schema != MANIFEST_SCHEMA {
            return Err(refused(format!("schema {}", document.schema)));
        }
        for folder in [&document.working_folder, &document.data_folder] {
            if !is_bundle_path(folder) {
                return Err(refused(format!("the folder {folder:?}")));
            }
        }
        let environment = variables(document.environment)?;
        let files = files(document.files)?;
        if !files
            .iter()
            .any(|file| file.path == document.program && file.program)
        {
            return Err(refused(format!(
                "the program {:?} is not listed as a program",
                document.program
            )));
        }
        Ok(BundleManifest {
            program: document.program,
            working_folder: document.working_folder,
            data_folder: document.data_folder,
            environment,
            files,
        })
    }

    pub fn read(root: &Path) -> Result<BundleManifest, ManifestError> {
        let bytes = std::fs::read(root.join(BUNDLE_MANIFEST))
            .map_err(|error| refused(error.to_string()))?;
        BundleManifest::parse(&bytes)
    }

    pub fn total_len(&self) -> u64 {
        self.files.iter().map(|file| file.size).sum()
    }
}

fn variables(documents: Vec<VariableDocument>) -> Result<Vec<BundleVariable>, ManifestError> {
    let mut seen = BTreeSet::new();
    let mut environment = Vec::with_capacity(documents.len());
    for variable in documents {
        if !BUNDLE_VARIABLES.contains(&variable.name.as_str()) {
            return Err(refused(format!("the variable {:?}", variable.name)));
        }
        if !seen.insert(variable.name.clone()) {
            return Err(refused(format!("the variable {:?} twice", variable.name)));
        }
        if !variable.path.is_empty() && !is_bundle_path(&variable.path) {
            return Err(refused(format!("the variable path {:?}", variable.path)));
        }
        environment.push(BundleVariable {
            name: variable.name,
            path: variable.path,
        });
    }
    Ok(environment)
}

fn files(documents: Vec<FileDocument>) -> Result<Vec<BundleFile>, ManifestError> {
    if documents.len() > MAX_BUNDLE_FILES {
        return Err(refused(format!(
            "{} files, more than {MAX_BUNDLE_FILES}",
            documents.len()
        )));
    }
    let mut seen = BTreeSet::new();
    let mut total: u64 = 0;
    let mut files = Vec::with_capacity(documents.len());
    for file in documents {
        if !is_bundle_path(&file.path) || file.path == BUNDLE_MANIFEST {
            return Err(refused(format!("the file path {:?}", file.path)));
        }
        if !seen.insert(file.path.clone()) {
            return Err(refused(format!("the file {:?} twice", file.path)));
        }
        if file.size > MAX_BUNDLE_FILE_LEN {
            return Err(refused(format!(
                "{:?} holds {} bytes, more than {MAX_BUNDLE_FILE_LEN}",
                file.path, file.size
            )));
        }
        total = total.saturating_add(file.size);
        if total > MAX_BUNDLE_LEN {
            return Err(refused(format!("more than {MAX_BUNDLE_LEN} bytes in all")));
        }
        let sha256 = Sha256Digest::from_hex(&file.sha256)
            .ok_or_else(|| refused(format!("the digest of {:?}", file.path)))?;
        files.push(BundleFile {
            path: file.path,
            size: file.size,
            sha256,
            program: file.program,
        });
    }
    let folders: BTreeSet<&str> = seen
        .iter()
        .flat_map(|path| {
            path.match_indices(PATH_SEPARATOR)
                .map(|(at, _)| &path[..at])
        })
        .collect();
    if let Some(path) = seen.iter().find(|path| folders.contains(path.as_str())) {
        return Err(refused(format!("{path:?} is a file and a folder")));
    }
    Ok(files)
}
