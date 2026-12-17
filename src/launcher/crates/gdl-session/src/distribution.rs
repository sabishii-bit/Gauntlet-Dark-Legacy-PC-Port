pub const DEBIAN_WEBKIT_PACKAGE: &str = "libwebkit2gtk-4.1-0";

const DEBIAN_FAMILY: [&str; 2] = ["debian", "ubuntu"];
const ID_KEY: &str = "ID";
const ID_LIKE_KEY: &str = "ID_LIKE";
const ASSIGN: char = '=';
const QUOTES: [char; 2] = ['"', '\''];

pub fn webkit_package(os_release: &str) -> Option<&'static str> {
    let id = value(os_release, ID_KEY);
    let like = value(os_release, ID_LIKE_KEY);
    let mut family = id
        .into_iter()
        .chain(like.into_iter().flat_map(str::split_whitespace));
    family
        .any(|name| DEBIAN_FAMILY.contains(&name))
        .then_some(DEBIAN_WEBKIT_PACKAGE)
}

fn value<'a>(os_release: &'a str, key: &str) -> Option<&'a str> {
    os_release
        .lines()
        .filter_map(|line| line.trim().split_once(ASSIGN))
        .rev()
        .find(|(name, _)| *name == key)
        .map(|(_, value)| unquoted(value.trim()))
}

fn unquoted(value: &str) -> &str {
    QUOTES
        .iter()
        .find_map(|&quote| value.strip_prefix(quote)?.strip_suffix(quote))
        .unwrap_or(value)
}

#[cfg(test)]
mod tests {
    use super::*;

    const UBUNTU_24_04: &str = "PRETTY_NAME=\"Ubuntu 24.04.5 LTS\"
NAME=\"Ubuntu\"
VERSION_ID=\"24.04\"
VERSION=\"24.04.5 LTS (Noble Numbat)\"
VERSION_CODENAME=noble
ID=ubuntu
ID_LIKE=debian
HOME_URL=\"https://www.ubuntu.com/\"
SUPPORT_URL=\"https://help.ubuntu.com/\"
BUG_REPORT_URL=\"https://bugs.launchpad.net/ubuntu/\"
PRIVACY_POLICY_URL=\"https://www.ubuntu.com/legal/terms-and-policies/privacy-policy\"
UBUNTU_CODENAME=noble
LOGO=ubuntu-logo
";

    const DEBIAN_12: &str = "PRETTY_NAME=\"Debian GNU/Linux 12 (bookworm)\"
NAME=\"Debian GNU/Linux\"
VERSION_ID=\"12\"
VERSION=\"12 (bookworm)\"
VERSION_CODENAME=bookworm
ID=debian
HOME_URL=\"https://www.debian.org/\"
SUPPORT_URL=\"https://www.debian.org/support\"
BUG_REPORT_URL=\"https://bugs.debian.org/\"
";

    const LINUX_MINT_22: &str = "NAME=\"Linux Mint\"
VERSION=\"22 (Wilma)\"
ID=linuxmint
ID_LIKE=\"ubuntu debian\"
PRETTY_NAME=\"Linux Mint 22\"
VERSION_ID=\"22\"
HOME_URL=\"https://www.linuxmint.com/\"
SUPPORT_URL=\"https://forums.linuxmint.com/\"
BUG_REPORT_URL=\"http://linuxmint-troubleshooting-guide.readthedocs.io/en/latest/\"
PRIVACY_POLICY_URL=\"https://www.linuxmint.com/\"
VERSION_CODENAME=wilma
UBUNTU_CODENAME=noble
";

    const FEDORA_41: &str = "NAME=\"Fedora Linux\"
VERSION=\"41 (Workstation Edition)\"
RELEASE_TYPE=stable
ID=fedora
VERSION_ID=41
VERSION_CODENAME=\"\"
PLATFORM_ID=\"platform:f41\"
PRETTY_NAME=\"Fedora Linux 41 (Workstation Edition)\"
ANSI_COLOR=\"0;38;2;60;110;180\"
LOGO=fedora-logo-icon
CPE_NAME=\"cpe:/o:fedoraproject:fedora:41\"
DEFAULT_HOSTNAME=\"fedora\"
HOME_URL=\"https://fedoraproject.org/\"
SUPPORT_URL=\"https://ask.fedoraproject.org/\"
BUG_REPORT_URL=\"https://bugzilla.redhat.com/\"
REDHAT_BUGZILLA_PRODUCT=\"Fedora\"
REDHAT_BUGZILLA_PRODUCT_VERSION=41
REDHAT_SUPPORT_PRODUCT=\"Fedora\"
REDHAT_SUPPORT_PRODUCT_VERSION=41
SUPPORT_END=2025-12-15
VARIANT=\"Workstation Edition\"
VARIANT_ID=workstation
";

    const ARCH: &str = "NAME=\"Arch Linux\"
PRETTY_NAME=\"Arch Linux\"
ID=arch
BUILD_ID=rolling
ANSI_COLOR=\"38;2;23;147;209\"
HOME_URL=\"https://archlinux.org/\"
DOCUMENTATION_URL=\"https://wiki.archlinux.org/\"
SUPPORT_URL=\"https://bbs.archlinux.org/\"
BUG_REPORT_URL=\"https://gitlab.archlinux.org/groups/archlinux/-/issues\"
PRIVACY_POLICY_URL=\"https://terms.archlinux.org/docs/privacy-policy/\"
LOGO=archlinux-logo
";

    #[test]
    fn the_debian_family_is_named_its_package() {
        assert_eq!(DEBIAN_WEBKIT_PACKAGE, "libwebkit2gtk-4.1-0");
        for os_release in [UBUNTU_24_04, DEBIAN_12, LINUX_MINT_22] {
            assert_eq!(webkit_package(os_release), Some(DEBIAN_WEBKIT_PACKAGE));
        }
    }

    #[test]
    fn other_distributions_are_named_no_package() {
        for os_release in [FEDORA_41, ARCH, ""] {
            assert_eq!(webkit_package(os_release), None);
        }
    }

    #[test]
    fn quoting_and_spacing_are_read_as_os_release_writes_them() {
        for os_release in [
            "ID=\"ubuntu\"",
            "ID='debian'",
            "ID=pop\nID_LIKE=\"ubuntu debian\"",
            "ID=elementary\nID_LIKE='ubuntu'",
            "ID=zorin\nID_LIKE=\"ubuntu  debian\"",
            "  ID=debian  ",
            "ID=other\r\nID_LIKE=debian\r\n",
            "ID=fedora\nID=ubuntu",
        ] {
            assert_eq!(
                webkit_package(os_release),
                Some(DEBIAN_WEBKIT_PACKAGE),
                "{os_release:?}"
            );
        }
        for os_release in [
            "#ID=debian",
            "ID=ubuntu\nID=fedora",
            "NAME=debian",
            "ID=debian-derivative",
            "ID=\"Debian\"",
            "ID=\"debian",
            "ID_LIKE=\"rhel centos fedora\"",
            "VERSION_CODENAME=ubuntu",
            "UBUNTU_CODENAME=noble",
        ] {
            assert_eq!(webkit_package(os_release), None, "{os_release:?}");
        }
    }
}
