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

impl Slot {
    /// The console's wire name, used in a wrong-slot refusal's wording arguments.
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Gamecube => "gamecube",
            Self::N64 => "n64",
            Self::Dreamcast => "dreamcast",
        }
    }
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

impl From<gdl_media::Console> for Slot {
    fn from(console: gdl_media::Console) -> Self {
        match console {
            gdl_media::Console::GameCube => Self::Gamecube,
            gdl_media::Console::Nintendo64 => Self::N64,
            gdl_media::Console::Dreamcast => Self::Dreamcast,
        }
    }
}

/// A known folder or the session's own game log, never an arbitrary file to open.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, try_from = "String")]
pub enum LocationKind {
    GameFolder,
    Saves,
    Settings,
    GameLog,
    LauncherLogs,
}

impl TryFrom<String> for LocationKind {
    type Error = String;

    fn try_from(value: String) -> Result<Self, Self::Error> {
        match value.as_str() {
            "gameFolder" => Ok(Self::GameFolder),
            "saves" => Ok(Self::Saves),
            "settings" => Ok(Self::Settings),
            "gameLog" => Ok(Self::GameLog),
            "launcherLogs" => Ok(Self::LauncherLogs),
            _ => Err(format!("Unknown location kind {value:?}")),
        }
    }
}

/// The preferences the page may change; an omitted size leaves the existing choice alone.
#[derive(Clone, Debug, Default, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PrefsPatch {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub text_size: Option<f64>,
}

impl<'de> Deserialize<'de> for PrefsPatch {
    fn deserialize<D: serde::Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        struct PatchVisitor;

        impl<'de> serde::de::Visitor<'de> for PatchVisitor {
            type Value = PrefsPatch;

            fn expecting(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
                formatter.write_str("an object with an optional numeric textSize")
            }

            fn visit_map<A: serde::de::MapAccess<'de>>(
                self,
                mut map: A,
            ) -> Result<Self::Value, A::Error> {
                let mut text_size = None;
                while let Some(key) = map.next_key::<String>()? {
                    if key != "textSize" {
                        return Err(serde::de::Error::unknown_field(&key, &["textSize"]));
                    }
                    if text_size.is_some() {
                        return Err(serde::de::Error::duplicate_field("textSize"));
                    }
                    text_size = Some(map.next_value::<f64>()?);
                }
                Ok(PrefsPatch { text_size })
            }
        }

        // Only an object is a patch; positional arrays and a present null are not omissions.
        deserializer.deserialize_map(PatchVisitor)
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

/// The optional expansion named by a page command.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, try_from = "String")]
pub enum ExpansionId {
    N64,
    Dreamcast,
}

impl TryFrom<String> for ExpansionId {
    type Error = String;

    fn try_from(value: String) -> Result<Self, Self::Error> {
        match value.as_str() {
            "n64" => Ok(Self::N64),
            "dreamcast" => Ok(Self::Dreamcast),
            _ => Err(format!("Unknown expansion {value:?}")),
        }
    }
}

impl From<ExpansionId> for gdl_extract::Expansion {
    fn from(value: ExpansionId) -> Self {
        match value {
            ExpansionId::N64 => Self::N64,
            ExpansionId::Dreamcast => Self::Dreamcast,
        }
    }
}

impl From<gdl_extract::Expansion> for ExpansionId {
    fn from(value: gdl_extract::Expansion) -> Self {
        match value {
            gdl_extract::Expansion::N64 => Self::N64,
            gdl_extract::Expansion::Dreamcast => Self::Dreamcast,
        }
    }
}

/// The expansion tree the page may name, with no arbitrary path accepted.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields, try_from = "String")]
pub enum TreeNameView {
    #[serde(rename = "extracted")]
    On,
    #[serde(rename = "extracted.off")]
    Off,
}

impl TryFrom<String> for TreeNameView {
    type Error = String;

    fn try_from(value: String) -> Result<Self, Self::Error> {
        match value.as_str() {
            "extracted" => Ok(Self::On),
            "extracted.off" => Ok(Self::Off),
            _ => Err(format!("Unknown expansion tree {value:?}")),
        }
    }
}

impl From<TreeNameView> for gdl_install::expansions::TreeName {
    fn from(value: TreeNameView) -> Self {
        match value {
            TreeNameView::On => Self::On,
            TreeNameView::Off => Self::Off,
        }
    }
}

impl From<gdl_install::expansions::TreeName> for TreeNameView {
    fn from(value: gdl_install::expansions::TreeName) -> Self {
        match value {
            gdl_install::expansions::TreeName::On => Self::On,
            gdl_install::expansions::TreeName::Off => Self::Off,
        }
    }
}

/// One expansion change, without a source dump or a caller-selected filesystem path.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(
    tag = "kind",
    rename_all = "camelCase",
    rename_all_fields = "camelCase",
    deny_unknown_fields
)]
pub enum ChangeRequestView {
    Remove,
    Keep { tree: TreeNameView },
    Enable { enabled: bool },
    Check { tree: Option<TreeNameView> },
    Forget,
    Adopt,
}

impl<'de> Deserialize<'de> for ChangeRequestView {
    fn deserialize<D: serde::Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        // Empty struct variants reject extra fields; internally tagged unit variants ignore them.
        #[derive(Deserialize)]
        #[serde(
            tag = "kind",
            rename_all = "camelCase",
            rename_all_fields = "camelCase",
            deny_unknown_fields
        )]
        enum Request {
            Remove {},
            Keep {
                tree: TreeNameView,
            },
            Enable {
                enabled: bool,
            },
            Check {
                #[serde(deserialize_with = "Option::deserialize")]
                tree: Option<TreeNameView>,
            },
            Forget {},
            Adopt {},
        }
        Ok(match Request::deserialize(deserializer)? {
            Request::Remove {} => Self::Remove,
            Request::Keep { tree } => Self::Keep { tree },
            Request::Enable { enabled } => Self::Enable { enabled },
            Request::Check { tree } => Self::Check { tree },
            Request::Forget {} => Self::Forget,
            Request::Adopt {} => Self::Adopt,
        })
    }
}

impl From<ChangeRequestView> for gdl_install::expansions::ChangeRequest {
    fn from(value: ChangeRequestView) -> Self {
        match value {
            ChangeRequestView::Remove => Self::Remove,
            ChangeRequestView::Keep { tree } => Self::Keep(tree.into()),
            ChangeRequestView::Enable { enabled } => Self::Enable(enabled),
            ChangeRequestView::Check { tree } => Self::Check(tree.map(Into::into)),
            ChangeRequestView::Forget => Self::Forget,
            ChangeRequestView::Adopt => Self::Adopt,
        }
    }
}

impl From<gdl_install::expansions::ChangeRequest> for ChangeRequestView {
    fn from(value: gdl_install::expansions::ChangeRequest) -> Self {
        match value {
            gdl_install::expansions::ChangeRequest::Remove => Self::Remove,
            gdl_install::expansions::ChangeRequest::Keep(tree) => Self::Keep { tree: tree.into() },
            gdl_install::expansions::ChangeRequest::Enable(enabled) => Self::Enable { enabled },
            gdl_install::expansions::ChangeRequest::Check(tree) => Self::Check {
                tree: tree.map(Into::into),
            },
            gdl_install::expansions::ChangeRequest::Forget => Self::Forget,
            gdl_install::expansions::ChangeRequest::Adopt => Self::Adopt,
        }
    }
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::{
        ChangeRequestView, ExpansionId, LocationKind, PrefsPatch, Purpose, Slot, TreeNameView,
        UpdateFrom,
    };

    #[test]
    fn location_names_take_only_the_documented_strings() {
        for (value, name) in [
            (LocationKind::GameFolder, "gameFolder"),
            (LocationKind::Saves, "saves"),
            (LocationKind::Settings, "settings"),
            (LocationKind::GameLog, "gameLog"),
            (LocationKind::LauncherLogs, "launcherLogs"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
            assert_eq!(
                serde_json::from_value::<LocationKind>(json!(name)).unwrap(),
                value
            );
        }
        for value in [
            json!(null),
            json!(true),
            json!(0),
            json!([]),
            json!({}),
            json!(""),
            json!("GameFolder"),
            json!("game_folder"),
            json!("gameLog "),
            json!(" gameLog"),
            json!("settings.json"),
            json!("gameLog\0"),
            json!({"gameLog": null}),
        ] {
            assert!(
                serde_json::from_value::<LocationKind>(value.clone()).is_err(),
                "{value}"
            );
        }
    }

    #[test]
    fn preferences_patch_accepts_only_an_optional_number() {
        let empty: PrefsPatch = serde_json::from_value(json!({})).unwrap();
        assert_eq!(empty.text_size, None);
        assert_eq!(serde_json::to_value(empty).unwrap(), json!({}));
        for size in crate::prefs::TEXT_SIZES {
            let patch: PrefsPatch = serde_json::from_value(json!({"textSize":size})).unwrap();
            assert_eq!(patch.text_size, Some(size));
            assert_eq!(
                serde_json::to_value(patch).unwrap(),
                json!({"textSize":size})
            );
        }
        // The session gives an out-of-range numeric size its typed refusal.
        let patch: PrefsPatch = serde_json::from_value(json!({"textSize":1.1})).unwrap();
        assert_eq!(patch.text_size, Some(1.1));
        for value in [
            json!(null),
            json!([]),
            json!([1.25]),
            json!(1.25),
            json!({"textSize":null}),
            json!({"textSize":"1.25"}),
            json!({"textSize":true}),
            json!({"textSize":{}}),
            json!({"textSize":1.25,"showExpansions":true}),
            json!({"text_size":1.25}),
            json!({"installation":"elsewhere"}),
        ] {
            assert!(
                serde_json::from_value::<PrefsPatch>(value.clone()).is_err(),
                "{value}"
            );
        }
        assert!(serde_json::from_str::<PrefsPatch>(r#"{"textSize":1,"textSize":2}"#).is_err());
    }

    #[test]
    fn expansion_names_take_only_the_documented_strings() {
        for (value, name) in [
            (ExpansionId::N64, "n64"),
            (ExpansionId::Dreamcast, "dreamcast"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
            assert_eq!(
                serde_json::from_value::<ExpansionId>(json!(name)).unwrap(),
                value
            );
            assert_eq!(
                ExpansionId::from(gdl_extract::Expansion::from(value)),
                value
            );
        }
        for (value, name) in [
            (TreeNameView::On, "extracted"),
            (TreeNameView::Off, "extracted.off"),
        ] {
            assert_eq!(serde_json::to_value(value).unwrap(), name);
            assert_eq!(
                serde_json::from_value::<TreeNameView>(json!(name)).unwrap(),
                value
            );
            assert_eq!(
                TreeNameView::from(gdl_install::expansions::TreeName::from(value)),
                value
            );
        }
        for value in [
            json!(null),
            json!(true),
            json!(0),
            json!([]),
            json!({}),
            json!(""),
            json!("N64"),
            json!("dc"),
            json!("n64 "),
            json!({"n64": null}),
        ] {
            assert!(
                serde_json::from_value::<ExpansionId>(value.clone()).is_err(),
                "{value}"
            );
        }
        for value in [
            json!(null),
            json!(true),
            json!(0),
            json!([]),
            json!({}),
            json!(""),
            json!("on"),
            json!("Extracted"),
            json!("../extracted"),
            json!({"extracted": null}),
        ] {
            assert!(
                serde_json::from_value::<TreeNameView>(value.clone()).is_err(),
                "{value}"
            );
        }
    }

    #[test]
    fn expansion_changes_refuse_unknown_and_incomplete_fields() {
        for request in [
            ChangeRequestView::Remove,
            ChangeRequestView::Keep {
                tree: TreeNameView::On,
            },
            ChangeRequestView::Keep {
                tree: TreeNameView::Off,
            },
            ChangeRequestView::Enable { enabled: true },
            ChangeRequestView::Enable { enabled: false },
            ChangeRequestView::Check { tree: None },
            ChangeRequestView::Check {
                tree: Some(TreeNameView::On),
            },
            ChangeRequestView::Forget,
            ChangeRequestView::Adopt,
        ] {
            let mut value = serde_json::to_value(request).unwrap();
            assert_eq!(
                serde_json::from_value::<ChangeRequestView>(value.clone()).unwrap(),
                request
            );
            assert_eq!(
                ChangeRequestView::from(gdl_install::expansions::ChangeRequest::from(request)),
                request
            );
            value["extra"] = json!(true);
            assert!(
                serde_json::from_value::<ChangeRequestView>(value.clone()).is_err(),
                "{value}"
            );
        }
        for value in [
            json!({}),
            json!("remove"),
            json!({"kind":"Remove"}),
            json!({"kind":"install"}),
            json!({"kind":"keep"}),
            json!({"kind":"keep","tree":null}),
            json!({"kind":"enable"}),
            json!({"kind":"enable","enabled":"true"}),
            json!({"kind":"check"}),
            json!({"kind":"check","tree":"elsewhere"}),
            json!({"kind":"remove","tree":"extracted"}),
        ] {
            assert!(
                serde_json::from_value::<ChangeRequestView>(value.clone()).is_err(),
                "{value}"
            );
        }
    }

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
