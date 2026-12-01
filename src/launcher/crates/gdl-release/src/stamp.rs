//! What every JSON state file of the launcher's records of who may change it, an installation's
//! and an update check's alike: its schema and the lowest launcher version allowed to change it,
//! and the rule a launcher holds that stamp to, spelt once for every kind of file.

use crate::Version;

/// The first schema of every kind of state file.
pub const FIRST_SCHEMA: u64 = 1;

/// The lowest launcher version allowed to change a state file of schema 1, which every such file
/// records, an update check and every state file of an installation alike. It is the first
/// launcher's version, not the writer's own: a file that a later launcher writes in a schema
/// every launcher reads stays one that every launcher may change.
pub const MIN_LAUNCHER: &str = "1.0.0-beta";

/// Whether `schema` is one that a launcher reading a kind of state file in schemas up to
/// `known_schema` knows: from [`FIRST_SCHEMA`] to that one.
pub(crate) fn schema_known(schema: u64, known_schema: u64) -> bool {
    (FIRST_SCHEMA..=known_schema).contains(&schema)
}

/// Whether a launcher of version `running`, which reads a kind of state file in schemas up to
/// `known_schema`, may change one stamped with `schema` and the lowest launcher `min_launcher`:
/// not when it knows no such schema, nor when the file asks for a later launcher. Versions compare
/// by precedence, so build metadata alone never closes a file.
pub fn stamp_allows(
    schema: u64,
    min_launcher: &Version,
    known_schema: u64,
    running: &Version,
) -> bool {
    schema_known(schema, known_schema) && min_launcher <= running
}

#[cfg(test)]
mod tests {
    use super::{FIRST_SCHEMA, MIN_LAUNCHER, schema_known, stamp_allows};
    use crate::Version;

    /// The version `text` names.
    fn version(text: &str) -> Version {
        Version::parse(text).unwrap()
    }

    #[test]
    fn a_schema_is_known_from_the_first_to_the_latest_read() {
        assert!(schema_known(FIRST_SCHEMA, FIRST_SCHEMA));
        assert!(schema_known(1, 2));
        assert!(schema_known(2, 2));
        assert!(!schema_known(0, 2));
        assert!(!schema_known(3, 2));
        assert!(!schema_known(u64::MAX, 2));
    }

    #[test]
    fn a_stamp_allows_a_launcher_its_schema_and_version_admit() {
        let first = version(MIN_LAUNCHER);
        let built = version("1.0.0-beta+build.7");
        let later = version("1.0.1");
        for (what, schema, min_launcher, known, running, allowed) in [
            ("the first launcher's own stamp", 1, &first, 1, &first, true),
            ("a later launcher", 1, &first, 1, &later, true),
            (
                "an earlier schema than the latest read",
                1,
                &first,
                2,
                &first,
                true,
            ),
            ("build metadata on the launcher", 1, &first, 1, &built, true),
            ("build metadata on the stamp", 1, &built, 1, &first, true),
            ("a later schema", 2, &first, 1, &later, false),
            ("no schema at all", 0, &first, 1, &first, false),
            ("a later launcher asked for", 1, &later, 1, &first, false),
        ] {
            assert_eq!(
                stamp_allows(schema, min_launcher, known, running),
                allowed,
                "{what}"
            );
        }
    }
}
