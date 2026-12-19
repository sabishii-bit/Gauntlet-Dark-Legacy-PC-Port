use std::collections::BTreeMap;

use gdl_release::{Keyring, ReleaseError, Version};
use serde::Deserialize;

const VECTORS: &str = include_str!(concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/../../../../tests/scripts/data/launcher/signature-vectors.json"
));

const NO_TRUSTED_KEY: &str = "signed by no key this launcher trusts";

const TEST_KEY: &str = "testKey";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Vectors {
    schema: u32,
    keys: BTreeMap<String, String>,
    cases: Vec<Case>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields, rename_all = "camelCase")]
struct Case {
    name: String,
    signer: String,
    edited: bool,
    keys: Vec<String>,
    list: String,
    list_name: String,
    version: String,
    signature: String,
    refusal: Option<String>,
}

fn vectors() -> Vectors {
    serde_json::from_str(VECTORS).unwrap_or_else(|error| panic!("signature-vectors.json: {error}"))
}

fn refusal(keyring: &Keyring, case: &Case) -> Option<String> {
    let version =
        Version::parse(&case.version).unwrap_or_else(|error| panic!("{}: {error}", case.name));
    match keyring.verify_list(
        case.list.as_bytes(),
        &case.list_name,
        &version,
        case.signature.as_bytes(),
    ) {
        Ok(()) => None,
        Err(ReleaseError::Signature { detail }) => Some(detail.into_string()),
        Err(error) => panic!("{}: {error}", case.name),
    }
}

#[test]
fn every_case_gets_the_verdict_the_release_scripts_expect() {
    let vectors = vectors();
    assert_eq!(vectors.schema, 1);
    assert!(!vectors.cases.is_empty());
    for case in &vectors.cases {
        assert!(
            vectors.keys.contains_key(&case.signer),
            "{}: no key is named {}",
            case.name,
            case.signer
        );
        let lines: Vec<&str> = case
            .keys
            .iter()
            .map(|name| vectors.keys[name].as_str())
            .collect();
        let keyring = Keyring::of(&lines).unwrap_or_else(|error| panic!("{}: {error}", case.name));
        assert_eq!(refusal(&keyring, case), case.refusal, "{}", case.name);
    }
}

#[test]
fn no_vector_key_but_the_tests_own_is_one_this_build_trusts() {
    let vectors = vectors();
    let built_in = Keyring::release();
    let unedited: Vec<&Case> = vectors
        .cases
        .iter()
        .filter(|case| !case.edited && case.signer != TEST_KEY)
        .collect();
    assert!(unedited.iter().any(|case| case.refusal.is_none()));
    for case in unedited {
        assert_eq!(
            refusal(&built_in, case).as_deref(),
            Some(NO_TRUSTED_KEY),
            "{}",
            case.name
        );
    }
}
