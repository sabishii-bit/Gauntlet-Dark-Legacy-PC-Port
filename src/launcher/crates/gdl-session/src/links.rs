//! The fixed destinations the page may ask the system to open.

use gdl_release::{GITHUB_HOST, REPOSITORY};

/// How a permitted link is resolved.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LinkTarget {
    Repository,
    Releases,
    Fixed(&'static str),
}

/// The complete set of link ids accepted from the page.
pub const LINKS: [(&str, LinkTarget); 4] = [
    ("project", LinkTarget::Repository),
    ("releases", LinkTarget::Releases),
    (
        "webview2",
        LinkTarget::Fixed("https://developer.microsoft.com/microsoft-edge/webview2/"),
    ),
    (
        "webview2Standalone",
        LinkTarget::Fixed("https://developer.microsoft.com/microsoft-edge/webview2/#download"),
    ),
];

/// Resolves an allowed id to its fixed address.
pub fn link_url(id: &str) -> Option<String> {
    let (_, target) = LINKS.iter().find(|(allowed, _)| id == *allowed)?;
    let repository = format!("https://{GITHUB_HOST}/{REPOSITORY}");
    Some(match target {
        LinkTarget::Repository => repository,
        LinkTarget::Releases => format!("{repository}/releases"),
        LinkTarget::Fixed(url) => (*url).into(),
    })
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeSet;

    use super::{LINKS, link_url};

    #[test]
    fn every_id_opens_a_github_or_microsoft_https_url() {
        let urls: BTreeSet<_> = LINKS.iter().map(|(id, _)| link_url(id).unwrap()).collect();
        assert_eq!(urls.len(), LINKS.len());
        for url in urls {
            let authority = url.strip_prefix("https://").unwrap().split('/').next();
            assert!(matches!(
                authority,
                Some("github.com" | "developer.microsoft.com")
            ));
        }
        assert_eq!(
            link_url("project").as_deref(),
            Some("https://github.com/sabishii-bit/Gauntlet-Dark-Legacy-PC-Port")
        );
        assert_eq!(
            link_url("releases").unwrap(),
            format!("{}/releases", link_url("project").unwrap())
        );
        assert_eq!(
            link_url("webview2Standalone").unwrap(),
            format!("{}#download", link_url("webview2").unwrap())
        );
    }

    #[test]
    fn the_project_page_is_the_one_link_to_the_repository() {
        let project = link_url("project").unwrap();
        let to_repository: Vec<_> = LINKS
            .iter()
            .filter(|(id, _)| link_url(id).as_deref() == Some(project.as_str()))
            .map(|(id, _)| *id)
            .collect();
        assert_eq!(to_repository, ["project"]);
        assert_eq!(link_url("source"), None);
    }

    #[test]
    fn an_unknown_id_opens_nothing() {
        for id in [
            "",
            "Project",
            "project ",
            "source",
            "releases/1.0.1",
            "https://github.com/",
            "https://developer.microsoft.com/",
            "file:///tmp/game",
            "javascript:alert(1)",
            "webview2Standalone\0",
        ] {
            assert_eq!(link_url(id), None, "{id:?}");
        }
    }
}
