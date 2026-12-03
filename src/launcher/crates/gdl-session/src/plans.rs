//! Server-held plans are consumed once; a page receives only an identifier and a display view.

use std::collections::VecDeque;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU64, Ordering};

use gdl_install::InstallPlan;
use gdl_media::GameCubeImage;
use gdl_release::{Release, Version};
use serde::Serialize;

use crate::error::SessionError;
use crate::job::{PhaseSpec, Unit};

/// The most plans retained, with the oldest discarded when a new one exceeds the limit.
pub const MAX_PLANS: usize = 16;
static NEXT_PLAN_ID: AtomicU64 = AtomicU64::new(1);

/// A process-local, single-use reference to a plan kept in Rust.
#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
#[serde(transparent)]
pub struct PlanId(String);

impl PlanId {
    /// The identifier the page sends back when it starts this plan.
    pub fn as_str(&self) -> &str {
        &self.0
    }
}

pub(crate) enum StoredPlan {
    Install {
        folder: PathBuf,
        plan: Box<InstallPlan>,
        image: GameCubeImage,
    },
    Recover {
        folder: PathBuf,
    },
    Update {
        folder: PathBuf,
        source: StoredSource,
        phases: Vec<PhaseSpec>,
    },
}

/// The source chosen during planning, with an offered file's version pinned until its job.
pub(crate) enum StoredSource {
    Bundled,
    Offered { path: PathBuf, version: Version },
    Release(Box<Release>),
}

#[derive(Default)]
pub(crate) struct Plans(VecDeque<(PlanId, StoredPlan)>);

impl Plans {
    pub(crate) fn insert(&mut self, plan: StoredPlan) -> PlanId {
        let number = NEXT_PLAN_ID
            .fetch_update(Ordering::Relaxed, Ordering::Relaxed, |n| n.checked_add(1))
            .expect("plan identifiers exhausted");
        let id = PlanId(format!("p-{number}"));
        self.0.push_back((id.clone(), plan));
        if self.0.len() > MAX_PLANS {
            self.0.pop_front();
        }
        id
    }

    pub(crate) fn take(&mut self, id: &str) -> Result<StoredPlan, SessionError> {
        let index = self
            .0
            .iter()
            .position(|(known, _)| known.as_str() == id)
            .ok_or_else(|| SessionError::PlanUnknown { plan: id.into() })?;
        Ok(self.0.remove(index).expect("plan exists").1)
    }
}

/// Every recovery phase is non-cancellable except while its worker holds for a lock or game.
pub(crate) fn recovery_phases() -> Vec<PhaseSpec> {
    [
        gdl_install::RECOVER_INSTALL,
        gdl_install::RECOVER_UPDATE,
        gdl_install::expansions::RECOVER_EXPANSION,
        gdl_install::FINISH_CLEANUP,
    ]
    .into_iter()
    .map(|id| PhaseSpec {
        id: id.0,
        unit: Unit::None,
        cancellable: false,
        bytes: None,
    })
    .collect()
}

/// The install's running byte total covers all measurable phases, including its first check.
pub(crate) fn install_phases() -> Vec<PhaseSpec> {
    let mut phases = recovery_phases();
    phases.extend(
        [
            gdl_install::CHECK_DISC,
            gdl_install::PREPARE,
            gdl_install::GET_RUNTIME,
            gdl_install::COPY_DISC_FILES,
        ]
        .into_iter()
        .map(byte_phase),
    );
    #[cfg(windows)]
    phases.push(byte_phase(gdl_install::PERSONALISE));
    phases.extend(
        [gdl_install::COPY_LAUNCHER, gdl_install::CHECK_GAME]
            .into_iter()
            .map(byte_phase),
    );
    phases.push(PhaseSpec {
        id: gdl_install::PUBLISH.0,
        unit: Unit::None,
        cancellable: false,
        bytes: None,
    });
    phases
}

fn byte_phase(id: gdl_files::PhaseId) -> PhaseSpec {
    PhaseSpec {
        id: id.0,
        unit: Unit::Bytes,
        cancellable: true,
        bytes: None,
    }
}

/// The update takes its lock before recovery, then becomes non-cancellable at the swap.
pub(crate) fn update_phases(release: bool) -> Vec<PhaseSpec> {
    let mut phases = vec![PhaseSpec {
        id: gdl_install::CHECK_INSTALLED.0,
        unit: Unit::None,
        cancellable: true,
        bytes: None,
    }];
    phases.extend(recovery_phases());
    if release {
        phases.push(byte_phase(gdl_install::DOWNLOAD));
    }
    phases.extend(
        [gdl_install::VERIFY_DOWNLOAD, gdl_install::STAGE]
            .into_iter()
            .map(byte_phase),
    );
    phases.extend(
        [
            (gdl_install::CHECK_GAME, true),
            (gdl_install::SWAP, false),
            (gdl_install::CLEANUP, false),
        ]
        .into_iter()
        .map(|(id, cancellable)| PhaseSpec {
            id: id.0,
            unit: Unit::None,
            cancellable,
            bytes: None,
        }),
    );
    phases
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn plans_are_single_use_bounded_and_unique_across_stores() {
        let mut plans = Plans::default();
        let first = plans.insert(StoredPlan::Recover {
            folder: "first".into(),
        });
        let next = Plans::default().insert(StoredPlan::Recover {
            folder: "other".into(),
        });
        assert_ne!(first, next);
        let mut last = first.clone();
        for n in 0..MAX_PLANS {
            last = plans.insert(StoredPlan::Recover {
                folder: n.to_string().into(),
            });
        }
        assert_eq!(
            plans.take(first.as_str()).err().unwrap().rule(),
            "planUnknown"
        );
        assert!(matches!(
            plans.take(last.as_str()).unwrap(),
            StoredPlan::Recover { .. }
        ));
        assert_eq!(
            plans.take(last.as_str()).err().unwrap().rule(),
            "planUnknown"
        );
        assert!(last.as_str().starts_with("p-"));
    }

    #[test]
    fn updates_keep_recovery_after_the_lock_and_cancel_only_before_the_swap() {
        for release in [false, true] {
            let phases = update_phases(release);
            let ids: Vec<_> = phases.iter().map(|phase| phase.id).collect();
            let mut expected = vec!["checkInstalled"];
            expected.extend(recovery_phases().iter().map(|phase| phase.id));
            if release {
                expected.push("download");
            }
            expected.extend(["verifyDownload", "stage", "checkGame", "swap", "cleanup"]);
            assert_eq!(ids, expected);
            assert_eq!(
                ids.iter().collect::<std::collections::BTreeSet<_>>().len(),
                ids.len()
            );
            for phase in phases {
                assert_eq!(
                    phase.cancellable,
                    matches!(
                        phase.id,
                        "checkInstalled" | "download" | "verifyDownload" | "stage" | "checkGame"
                    ),
                    "{}",
                    phase.id,
                );
                assert_eq!(
                    phase.unit,
                    if matches!(phase.id, "download" | "verifyDownload" | "stage") {
                        Unit::Bytes
                    } else {
                        Unit::None
                    },
                    "{}",
                    phase.id,
                );
            }
        }
    }
}
