use std::fs;
use std::path::Path;

use crate::platform;
use crate::probe::PROCESSES;
use crate::window_copy::{COPIES_KEPT, CopyEvent, PrivateFolder, SkipReason, is_copy_name};

use super::chain::{Discard, discard, partial_pid};
use super::tree::{is_folder, names, remove_tree};
use super::unpacking::BundleSource;

fn process_exists(pid: u32) -> bool {
    fs::symlink_metadata(Path::new(PROCESSES).join(pid.to_string())).is_ok()
}

pub(super) fn prune(
    folder: &PrivateFolder,
    source: &BundleSource,
    events: &mut dyn FnMut(CopyEvent),
) {
    let leaf = folder.handle();
    let Ok(listed) = names(leaf) else {
        return;
    };
    let mut bundles = Vec::new();
    for name in listed {
        let Some(text) = name.to_str() else {
            continue;
        };
        if text == source.hex() {
            continue;
        }
        if is_copy_name(text) {
            if let Ok(stat) = platform::stat_at_no_follow(leaf, &name)
                && is_folder(&stat)
            {
                bundles.push((stat.modified, name));
            }
        } else if partial_pid(text).is_some_and(|pid| !process_exists(pid))
            && remove_tree(leaf, &name).is_ok()
        {
            events(CopyEvent::Pruned(folder.path().join(&name)));
        }
    }
    bundles.sort_by(|(left_time, left), (right_time, right)| {
        right_time.cmp(left_time).then_with(|| left.cmp(right))
    });
    for (_, name) in bundles.into_iter().skip(COPIES_KEPT.saturating_sub(1)) {
        match discard(leaf, &name) {
            Ok(Discard::Removed) => events(CopyEvent::Pruned(folder.path().join(&name))),
            Ok(Discard::Busy) => events(CopyEvent::Skipped {
                folder: folder.path().join(&name),
                why: SkipReason::Busy,
            }),
            Err(_) => {}
        }
    }
}
