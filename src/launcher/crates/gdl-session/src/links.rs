//! The fixed destinations the page may ask the system to open.

use gdl_release::{GITHUB_HOST, REPOSITORY};

/// How a permitted link is resolved for the running build.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LinkTarget {
    Repository,
    Releases,
    SourceOfCommit,
    Fixed(&'static str),
}

/// The complete set of link ids accepted from the page.
pub const LINKS: [(&str, LinkTarget); 5] = [
    ("project", LinkTarget::Repository),
    ("releases", LinkTarget::Releases),
    ("source", LinkTarget::SourceOfCommit),
    (
        "webview2",
        LinkTarget::Fixed("https://developer.microsoft.com/microsoft-edge/webview2/"),
    ),
    (
        "webview2Standalone",
        LinkTarget::Fixed("https://developer.microsoft.com/microsoft-edge/webview2/#download"),
    ),
];

/// Resolves an allowed id; a build without a commit opens the repository for its source.
pub fn link_url(id: &str, commit: Option<&str>) -> Option<String> {
    let (_, target) = LINKS.iter().find(|(allowed, _)| id == *allowed)?;
    let repository = || format!("https://{GITHUB_HOST}/{REPOSITORY}");
    Some(match target {
        LinkTarget::Repository => repository(),
        LinkTarget::Releases => format!("{}/releases", repository()),
        LinkTarget::SourceOfCommit => match commit {
            Some(commit) => format!("{}/tree/{}", repository(), path_component(commit)),
            None => repository(),
        },
        LinkTarget::Fixed(url) => (*url).into(),
    })
}

/// A build identifier is one URL component, even when supplied by a local build environment.
fn path_component(value: &str) -> String {
    use std::fmt::Write;

    let mut encoded = String::new();
    for byte in value.bytes() {
        if byte.is_ascii_alphanumeric() || b"-._~".contains(&byte) {
            encoded.push(char::from(byte));
        } else {
            write!(&mut encoded, "%{byte:02X}").expect("writing to a string");
        }
    }
    encoded
}

#[cfg(test)]
mod tests {
    use std::collections::BTreeSet;

    use super::{LINKS, link_url};

    #[test]
    fn every_id_opens_a_github_or_microsoft_https_url() {
        let urls: BTreeSet<_> = LINKS
            .iter()
            .map(|(id, _)| link_url(id, Some("0123456789abcdef")).unwrap())
            .collect();
        assert_eq!(urls.len(), LINKS.len());
        for url in urls {
            let authority = url.strip_prefix("https://").unwrap().split('/').next();
            assert!(matches!(
                authority,
                Some("github.com" | "developer.microsoft.com")
            ));
        }
        assert_eq!(
            link_url("project", None).as_deref(),
            Some("https://github.com/sabishii-bit/Gauntlet-Dark-Legacy-PC-Port")
        );
        assert_eq!(
            link_url("releases", None).unwrap(),
            format!("{}/releases", link_url("project", None).unwrap())
        );
        assert_eq!(
            link_url("webview2Standalone", None).unwrap(),
            format!("{}#download", link_url("webview2", None).unwrap())
        );
    }

    #[test]
    fn the_source_names_the_commit_when_known() {
        let project = link_url("project", None).unwrap();
        assert_eq!(link_url("source", None), Some(project.clone()));
        assert_eq!(
            link_url("source", Some("0123456789abcdef")),
            Some(format!("{project}/tree/0123456789abcdef"))
        );
        assert_eq!(
            link_url("source", Some("build/a?b#c% d")),
            Some(format!("{project}/tree/build%2Fa%3Fb%23c%25%20d"))
        );
    }

    #[test]
    fn an_unknown_id_opens_nothing() {
        for id in [
            "",
            "Project",
            "project ",
            "releases/1.0.1",
            "https://github.com/",
            "https://developer.microsoft.com/",
            "file:///tmp/game",
            "javascript:alert(1)",
            "webview2Standalone\0",
        ] {
            assert_eq!(link_url(id, None), None, "{id:?}");
        }
    }
}
