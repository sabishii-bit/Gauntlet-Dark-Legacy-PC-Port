from collections import namedtuple
from pathlib import Path
import re

import payload

NAMES_SOURCE = Path("src/launcher/crates/gdl-release/src/names.rs")
REPOSITORY = re.compile(r'^pub const REPOSITORY: &str = "([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)";$', re.MULTILINE)
DOWNLOAD_ORIGIN = "https://github.com"
UPLOADED = "uploaded"
DIGEST = re.compile(r"sha256:([0-9a-f]{64})")
HEX_DIGITS = frozenset(b"0123456789abcdefABCDEF")
MAX_ASSET_LEN = 2 << 30
MAX_LIST_LEN = 64 << 10
TAG_PREFIX = "v"

FeedAsset = namedtuple("FeedAsset", "name url size sha256")
FeedRelease = namedtuple("FeedRelease", "tag version launcher checksums signature")


class FeedRefused(ValueError):
    pass


def repository(root):
    found = REPOSITORY.findall((Path(root) / NAMES_SOURCE).read_text(encoding="utf-8"))
    if len(found) != 1:
        raise ValueError(f"{NAMES_SOURCE.name} does not name the launcher's repository exactly once")
    return found[0]


def percent_decoded(path):
    data = path.encode("utf-8")
    decoded = bytearray()
    at = 0
    while at < len(data):
        if data[at] == ord("%"):
            pair = data[at + 1:at + 3]
            if len(pair) != 2 or not all(digit in HEX_DIGITS for digit in pair):
                return None
            decoded.append(int(pair, 16))
            at += 3
        else:
            decoded.append(data[at])
            at += 1
    try:
        return decoded.decode("utf-8")
    except UnicodeDecodeError:
        return None


class FeedProxy:
    def __init__(self, repository):
        self.repository = repository

    def releases(self, rows, platform):
        found = (self.take_row(row, platform) for row in rows)
        return [release for release in found if release is not None]

    @staticmethod
    def published(row):
        if not isinstance(row, dict) or row.get("draft") is not False:
            return None
        tag = row.get("tag_name")
        if not isinstance(tag, str) or not tag.startswith(TAG_PREFIX) or not payload.SEMVER.fullmatch(tag[1:]):
            return None
        return tag, tag[1:]

    def take_row(self, row, platform):
        published = self.published(row)
        if published is None:
            return None
        tag, version = published
        assets = row["assets"] if "assets" in row else []
        if not isinstance(assets, list):
            raise FeedRefused(f"Release {tag} lists its assets in no list, so launchers below it cannot check "
                              "for updates")
        launcher = self.asset(assets, tag, payload.launcher_asset(version, platform), MAX_ASSET_LEN)
        if launcher is None:
            return None
        named = [payload.checksums_asset(version, platform), payload.signature_asset(version, platform)]
        checksums, signature = (self.asset(assets, tag, name, MAX_LIST_LEN) for name in named)
        for name, asset in zip(named, (checksums, signature)):
            if asset is None:
                raise self.unsound(tag, name)
        return FeedRelease(tag, version, launcher, checksums, signature)

    @staticmethod
    def unsound(tag, name):
        return FeedRefused(f"Release {tag} has no sound {name}, so launchers below it cannot check for updates")

    def asset(self, assets, tag, name, most):
        named = [asset for asset in assets if isinstance(asset, dict) and asset.get("name") == name]
        if not named:
            return None
        if len(named) > 1:
            raise FeedRefused(f"Release {tag} carries {name} more than once, so launchers below it cannot check "
                              "for updates")
        asset = named[0]
        size = asset.get("size")
        digest = asset.get("digest")
        url = asset.get("browser_download_url")
        found = DIGEST.fullmatch(digest) if isinstance(digest, str) else None
        if (asset.get("state") != UPLOADED or type(size) is not int or not 1 <= size <= most or found is None
                or not isinstance(url, str) or not self.downloads_from(url, tag, name)):
            raise self.unsound(tag, name)
        return FeedAsset(name, url, size, found[1])

    def downloads_from(self, url, tag, name):
        if not url.startswith(DOWNLOAD_ORIGIN):
            return False
        path = url[len(DOWNLOAD_ORIGIN):]
        return (path.startswith("/") and "?" not in path and "#" not in path
                and percent_decoded(path) == f"/{self.repository}/releases/download/{tag}/{name}")
