//! Strict names accepted from the page, independent of the libraries' own types.

use serde::{Deserialize, Serialize};

/// Whether a folder is being opened as an installation or chosen for a fresh install.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, try_from = "String")]
pub enum Purpose {
    Installation,
    InstallDestination,
}

impl TryFrom<String> for Purpose {
    type Error = String;

    fn try_from(value: String) -> Result<Self, Self::Error> {
        match value.as_str() {
            "installation" => Ok(Self::Installation),
            "installDestination" => Ok(Self::InstallDestination),
            _ => Err(format!("Unknown folder purpose {value:?}")),
        }
    }
}

/// The console whose dump the page is asking the player to choose.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, try_from = "String")]
pub enum Slot {
    Gamecube,
    N64,
    Dreamcast,
}

impl TryFrom<String> for Slot {
    type Error = String;

    fn try_from(value: String) -> Result<Self, Self::Error> {
        match value.as_str() {
            "gamecube" => Ok(Self::Gamecube),
            "n64" => Ok(Self::N64),
            "dreamcast" => Ok(Self::Dreamcast),
            _ => Err(format!("Unknown source slot {value:?}")),
        }
    }
}

/// Whether an update chooses its newest source or uses the newer file offered by another start.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, try_from = "String")]
pub enum UpdateFrom {
    Auto,
    Offered,
}

impl TryFrom<String> for UpdateFrom {
    type Error = String;

    fn try_from(value: String) -> Result<Self, Self::Error> {
        match value.as_str() {
            "auto" => Ok(Self::Auto),
            "offered" => Ok(Self::Offered),
            _ => Err(format!("Unknown update source {value:?}")),
        }
    }
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::{Purpose, Slot, UpdateFrom};

    #[test]
    fn update_sources_take_only_the_documented_strings() {
        for (value, name) in [(UpdateFrom::Auto, "auto"), (UpdateFrom::Offered, "offered")] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
            assert_eq!(
                serde_json::from_value::<UpdateFrom>(json!(name)).unwrap(),
                value
            );
        }
        for value in [
            json!(""),
            json!("Auto"),
            json!("release"),
            json!("bundled"),
            json!(" auto"),
            json!("auto "),
            json!("offered\u{0}"),
            json!(0),
            json!(null),
            json!(true),
            json!(["auto"]),
            json!({"auto": null}),
            json!({"offered": {"extra": true}}),
        ] {
            assert!(
                serde_json::from_value::<UpdateFrom>(value.clone()).is_err(),
                "{value}"
            );
        }
    }

    #[test]
    fn purpose_and_slot_take_only_the_documented_strings() {
        for (value, name) in [
            (Purpose::Installation, "installation"),
            (Purpose::InstallDestination, "installDestination"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
            assert_eq!(
                serde_json::from_value::<Purpose>(json!(name)).unwrap(),
                value
            );
        }
        for (value, name) in [
            (Slot::Gamecube, "gamecube"),
            (Slot::N64, "n64"),
            (Slot::Dreamcast, "dreamcast"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
            assert_eq!(serde_json::from_value::<Slot>(json!(name)).unwrap(), value);
        }
    }

    #[test]
    fn unknown_variants_and_alternate_json_forms_are_refused() {
        for value in [
            json!(""),
            json!("Installation"),
            json!("install_destination"),
            json!(" installation"),
            json!("installation "),
            json!("install"),
            json!("installation\u{0}"),
            json!(0),
            json!(null),
            json!(true),
            json!(["installation"]),
            json!({"installation": null}),
            json!({"installation": {"extra": true}}),
        ] {
            assert!(
                serde_json::from_value::<Purpose>(value.clone()).is_err(),
                "{value}"
            );
        }
        for value in [
            json!(""),
            json!("Gamecube"),
            json!("gameCube"),
            json!("N64"),
            json!("dc"),
            json!("nintendo64"),
            json!(" n64"),
            json!("n64 "),
            json!("n64\u{0}"),
            json!(0),
            json!(null),
            json!(false),
            json!(["n64"]),
            json!({"n64": null}),
            json!({"n64": {"extra": true}}),
        ] {
            assert!(
                serde_json::from_value::<Slot>(value.clone()).is_err(),
                "{value}"
            );
        }
    }
}
