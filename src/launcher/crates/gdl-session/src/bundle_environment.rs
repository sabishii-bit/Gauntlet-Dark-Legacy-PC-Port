use std::ffi::{OsStr, OsString};
use std::path::{Path, PathBuf};

use gdl_install::LAUNCHER_IDENTIFIER;

pub type Environment = Vec<(OsString, OsString)>;

pub const LIBRARY_PATH: &str = "LD_LIBRARY_PATH";
pub const HOST_LIBRARY_PATH: &str = "GDL_HOST_LD_LIBRARY_PATH";
pub const DATA_DIRS: &str = "XDG_DATA_DIRS";
pub const DEFAULT_DATA_DIRS: &str = "/usr/local/share/:/usr/share/";
pub const BUNDLE_THEME: (&str, &str) = ("GTK_THEME", "Adwaita");
pub const BUNDLE_SETTINGS: (&str, &str) = ("GSETTINGS_BACKEND", "memory");
pub const PLUGIN_PATHS: [&str; 2] = ["GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_PATH_1_0"];
pub const REGISTRY: &str = "GST_REGISTRY_1_0";
pub const REGISTRY_FILE: &str = "gstreamer-registry.bin";
pub const HOST_MODULE_VARIABLES: [&str; 5] = [
    HOST_LIBRARY_PATH,
    "GIO_EXTRA_MODULES",
    "GTK_MODULES",
    "GTK3_MODULES",
    "WEBKIT_FORCE_SANDBOX",
];

const CACHE_HOME: &str = "XDG_CACHE_HOME";
const HOME: &str = "HOME";
const CACHE_FOLDER: &str = ".cache";
const PATH_LIST_SEPARATOR: &str = ":";

fn value<'a>(environment: &'a [(OsString, OsString)], name: &str) -> Option<&'a OsStr> {
    environment
        .iter()
        .find(|(variable, _)| variable == name)
        .map(|(_, value)| value.as_os_str())
}

fn without(environment: &[(OsString, OsString)], names: &[&str]) -> Environment {
    environment
        .iter()
        .filter(|(variable, _)| !names.iter().any(|name| variable == name))
        .cloned()
        .collect()
}

fn absolute(environment: &[(OsString, OsString)], name: &str) -> Option<PathBuf> {
    value(environment, name)
        .map(PathBuf::from)
        .filter(|path| path.is_absolute())
}

pub fn stash_library_path(environment: &[(OsString, OsString)], bundled: bool) -> Environment {
    let mut stashed = without(environment, &[HOST_LIBRARY_PATH]);
    if !bundled {
        return stashed;
    }
    let library_path = value(&stashed, LIBRARY_PATH).map(OsStr::to_os_string);
    stashed.retain(|(variable, _)| variable != LIBRARY_PATH);
    if let Some(library_path) = library_path {
        stashed.push((OsString::from(HOST_LIBRARY_PATH), library_path));
    }
    stashed
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct HostEnvironmentMemento {
    variables: Environment,
    folder: Option<PathBuf>,
}

impl HostEnvironmentMemento {
    pub fn capture(variables: Environment, folder: Option<PathBuf>) -> HostEnvironmentMemento {
        HostEnvironmentMemento { variables, folder }
    }

    pub fn restored(self, bundled: bool) -> HostEnvironmentMemento {
        let mut variables = without(&self.variables, &[HOST_LIBRARY_PATH]);
        if bundled && let Some(library_path) = value(&self.variables, HOST_LIBRARY_PATH) {
            variables.retain(|(variable, _)| variable != LIBRARY_PATH);
            variables.push((OsString::from(LIBRARY_PATH), library_path.to_os_string()));
        }
        HostEnvironmentMemento {
            variables,
            folder: self.folder,
        }
    }

    pub fn variables(&self) -> &[(OsString, OsString)] {
        &self.variables
    }

    pub fn working_folder(&self, exists: impl Fn(&Path) -> bool) -> Option<PathBuf> {
        self.folder
            .clone()
            .filter(|folder| exists(folder))
            .or_else(|| absolute(&self.variables, HOME))
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct BundleEnvironment {
    pub sets: Environment,
    pub removals: Vec<OsString>,
}

#[derive(Clone, Debug)]
pub struct BundleEnvironmentBuilder {
    root: PathBuf,
    variables: Vec<(String, String)>,
    data_folder: Option<String>,
    host: Environment,
}

impl BundleEnvironmentBuilder {
    pub fn new(root: &Path) -> BundleEnvironmentBuilder {
        BundleEnvironmentBuilder {
            root: root.to_path_buf(),
            variables: Vec::new(),
            data_folder: None,
            host: Vec::new(),
        }
    }

    pub fn variables(mut self, variables: &[(String, String)]) -> BundleEnvironmentBuilder {
        self.variables.extend_from_slice(variables);
        self
    }

    pub fn data_folder(mut self, folder: &str) -> BundleEnvironmentBuilder {
        self.data_folder = Some(folder.to_owned());
        self
    }

    pub fn host(mut self, environment: &[(OsString, OsString)]) -> BundleEnvironmentBuilder {
        self.host = environment.to_vec();
        self
    }

    fn in_bundle(&self, path: &str) -> OsString {
        if path.is_empty() {
            self.root.clone().into_os_string()
        } else {
            self.root.join(path).into_os_string()
        }
    }

    pub fn build(self) -> BundleEnvironment {
        let mut sets: Environment = self
            .variables
            .iter()
            .map(|(name, path)| (OsString::from(name), self.in_bundle(path)))
            .collect();
        if let Some(folder) = &self.data_folder {
            let mut dirs = self.in_bundle(folder);
            dirs.push(PATH_LIST_SEPARATOR);
            match value(&self.host, DATA_DIRS).filter(|host| !host.is_empty()) {
                Some(host) => dirs.push(host),
                None => dirs.push(DEFAULT_DATA_DIRS),
            }
            sets.push((OsString::from(DATA_DIRS), dirs));
        }
        for (name, setting) in [BUNDLE_THEME, BUNDLE_SETTINGS] {
            sets.push((OsString::from(name), OsString::from(setting)));
        }
        for name in PLUGIN_PATHS {
            sets.push((OsString::from(name), OsString::new()));
        }
        let cache = absolute(&self.host, CACHE_HOME)
            .or_else(|| absolute(&self.host, HOME).map(|home| home.join(CACHE_FOLDER)));
        if let Some(cache) = cache {
            sets.push((
                OsString::from(REGISTRY),
                cache
                    .join(LAUNCHER_IDENTIFIER)
                    .join(REGISTRY_FILE)
                    .into_os_string(),
            ));
        }
        BundleEnvironment {
            sets,
            removals: HOST_MODULE_VARIABLES.map(OsString::from).to_vec(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn given(pairs: &[(&str, &str)]) -> Environment {
        pairs
            .iter()
            .map(|&(name, value)| (OsString::from(name), OsString::from(value)))
            .collect()
    }

    #[cfg(unix)]
    fn set<'a>(environment: &'a BundleEnvironment, name: &str) -> Option<&'a OsStr> {
        value(&environment.sets, name)
    }

    #[test]
    fn the_entry_stashes_the_library_path_only_for_a_bundle() {
        let host = given(&[
            ("LD_LIBRARY_PATH", "/steam/lib"),
            ("GDL_HOST_LD_LIBRARY_PATH", "/stale"),
            ("LD_PRELOAD", "/steam/overlay.so"),
        ]);
        assert_eq!(
            stash_library_path(&host, true),
            given(&[
                ("LD_PRELOAD", "/steam/overlay.so"),
                ("GDL_HOST_LD_LIBRARY_PATH", "/steam/lib"),
            ])
        );
        assert_eq!(
            stash_library_path(&host, false),
            given(&[
                ("LD_LIBRARY_PATH", "/steam/lib"),
                ("LD_PRELOAD", "/steam/overlay.so"),
            ])
        );
        assert_eq!(
            stash_library_path(&given(&[("GDL_HOST_LD_LIBRARY_PATH", "/stale")]), true),
            given(&[])
        );
    }

    #[test]
    fn the_memento_gives_children_the_hosts_library_path_back_in_bundle_mode_only() {
        let window = given(&[
            ("HOME", "/home/deck"),
            ("GDL_HOST_LD_LIBRARY_PATH", "/steam/lib"),
        ]);
        let bundled = HostEnvironmentMemento::capture(window.clone(), None).restored(true);
        assert_eq!(
            bundled.variables(),
            given(&[("HOME", "/home/deck"), ("LD_LIBRARY_PATH", "/steam/lib")])
        );
        let plain = HostEnvironmentMemento::capture(window, None).restored(false);
        assert_eq!(plain.variables(), given(&[("HOME", "/home/deck")]));
        let round = stash_library_path(&given(&[("LD_LIBRARY_PATH", "/a:/b")]), true);
        assert_eq!(
            HostEnvironmentMemento::capture(round, None)
                .restored(true)
                .variables(),
            given(&[("LD_LIBRARY_PATH", "/a:/b")])
        );
    }

    #[cfg(unix)]
    #[test]
    fn the_memento_keeps_the_starting_folder_or_falls_back_to_home() {
        let memento = HostEnvironmentMemento::capture(
            given(&[("HOME", "/home/deck")]),
            Some(PathBuf::from("/home/deck/Downloads")),
        );
        assert_eq!(
            memento.working_folder(|_| true),
            Some(PathBuf::from("/home/deck/Downloads"))
        );
        assert_eq!(
            memento.working_folder(|_| false),
            Some(PathBuf::from("/home/deck"))
        );
        let homeless = HostEnvironmentMemento::capture(given(&[("HOME", "relative")]), None);
        assert_eq!(homeless.working_folder(|_| true), None);
    }

    #[cfg(unix)]
    #[test]
    fn the_bundle_sets_its_folders_and_removes_host_modules() {
        let root = Path::new("/home/deck/.cache/id/bin/window/abc");
        let built = BundleEnvironmentBuilder::new(root)
            .variables(&[
                ("GTK_DATA_PREFIX".into(), String::new()),
                ("GTK_PATH".into(), "usr/lib/gtk-3.0".into()),
            ])
            .data_folder("usr/share")
            .host(&given(&[
                ("HOME", "/home/deck"),
                ("XDG_DATA_DIRS", "/usr/share:/var/lib/flatpak/exports/share"),
            ]))
            .build();
        assert_eq!(set(&built, "GTK_DATA_PREFIX"), Some(root.as_os_str()));
        assert_eq!(
            set(&built, "GTK_PATH"),
            Some(root.join("usr/lib/gtk-3.0").as_os_str())
        );
        assert_eq!(
            set(&built, "XDG_DATA_DIRS"),
            Some(OsStr::new(
                "/home/deck/.cache/id/bin/window/abc/usr/share:/usr/share:/var/lib/flatpak/exports/share"
            ))
        );
        assert_eq!(set(&built, "GTK_THEME"), Some(OsStr::new("Adwaita")));
        assert_eq!(set(&built, "GSETTINGS_BACKEND"), Some(OsStr::new("memory")));
        for name in PLUGIN_PATHS {
            assert_eq!(set(&built, name), Some(OsStr::new("")));
        }
        assert_eq!(
            set(&built, REGISTRY),
            Some(
                Path::new("/home/deck/.cache")
                    .join(LAUNCHER_IDENTIFIER)
                    .join(REGISTRY_FILE)
                    .as_os_str()
            )
        );
        assert_eq!(
            built.removals,
            HOST_MODULE_VARIABLES.map(OsString::from).to_vec()
        );
    }

    #[cfg(unix)]
    #[test]
    fn the_data_folders_default_and_the_registry_needs_an_absolute_cache() {
        let root = Path::new("/b");
        let unset = BundleEnvironmentBuilder::new(root)
            .data_folder("usr/share")
            .host(&given(&[("XDG_DATA_DIRS", ""), ("HOME", "relative")]))
            .build();
        assert_eq!(
            set(&unset, "XDG_DATA_DIRS"),
            Some(OsStr::new("/b/usr/share:/usr/local/share/:/usr/share/"))
        );
        assert_eq!(set(&unset, REGISTRY), None);
        let cached = BundleEnvironmentBuilder::new(root)
            .host(&given(&[("XDG_CACHE_HOME", "/c"), ("HOME", "/home/deck")]))
            .build();
        assert_eq!(
            set(&cached, REGISTRY),
            Some(
                Path::new("/c")
                    .join(LAUNCHER_IDENTIFIER)
                    .join(REGISTRY_FILE)
                    .as_os_str()
            )
        );
        assert_eq!(set(&cached, "XDG_DATA_DIRS"), None);
    }
}
