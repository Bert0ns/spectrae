"""`./x android --bundle`: sign the release app bundle with the Play upload key and check it."""

from __future__ import annotations

import base64
import os
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path
from typing import Any
from xml.etree import ElementTree

from xlib import android, apk_check, common, release, release_package

# The bundle goes to Google Play with its own upload key, so it has its own variables: the APK's
# ANDROID_KEY* variables must never sign an upload by accident (docs/releasing.md).
UPLOAD_SIGNING_VARS = tuple(
    name.replace("ANDROID_", "ANDROID_UPLOAD_") for name in release_package.SIGNING_VARS
)
# Google's tool for reading a bundle and making APKs from it (Apache-2.0); not shipped.
BUNDLETOOL_VERSION = "1.18.3"
BUNDLETOOL_URL = (
    "https://github.com/google/bundletool/releases/download/"
    f"{BUNDLETOOL_VERSION}/bundletool-all-{BUNDLETOOL_VERSION}.jar"
)
BUNDLETOOL_SHA256 = "a099cfa1543f55593bc2ed16a70a7c67fe54b1747bb7301f37fdfd6d91028e29"
APPLICATION_ID = "io.github.bert0ns.spectrae"
ANDROID_XML_NS = "{http://schemas.android.com/apk/res/android}"
# Where AGP puts debugSymbolLevel = "FULL" symbols; Play reads them from the upload.
SYMBOLS_DIR = "BUNDLE-METADATA/com.android.tools.build.debugsymbols/arm64-v8a/"


def java_tool(name: str) -> str:
    """A JDK program from JAVA_HOME, else from PATH."""
    home = os.environ.get("JAVA_HOME")
    found = shutil.which(name, path=str(Path(home) / "bin")) if home else shutil.which(name)
    if not found:
        raise RuntimeError(f"{name} not found: install a JDK 17 or set JAVA_HOME")
    return found


def run_tool(command: list[str], what: str) -> str:
    """The tool's standard output. Passwords never go on the command line."""
    proc = subprocess.run(command, capture_output=True, text=True, timeout=600, check=False)
    if proc.returncode != 0:
        output = (proc.stderr + proc.stdout).strip()
        raise RuntimeError(f"{what} failed: {output[-300:]}")
    return proc.stdout


def sign_bundle(unsigned: Path, signed: Path, env: dict[str, str]) -> None:
    """jarsigner, as apksigner cannot sign bundles."""
    with tempfile.TemporaryDirectory() as tmp:
        keystore = Path(tmp) / "upload.keystore"
        keystore.write_bytes(base64.b64decode(env["ANDROID_UPLOAD_KEYSTORE_BASE64"]))
        run_tool(
            [
                java_tool("jarsigner"),
                "-keystore", str(keystore),
                "-storepass:env", "ANDROID_UPLOAD_KEYSTORE_PASSWORD",
                "-keypass:env", "ANDROID_UPLOAD_KEY_PASSWORD",
                "-signedjar", str(signed),
                str(unsigned),
                env["ANDROID_UPLOAD_KEY_ALIAS"],
            ],
            "jarsigner",
        )  # fmt: skip
    # -verify exits 0 for an unsigned file too, so look for the verdict.
    verdict = run_tool(
        [java_tool("jarsigner"), "-J-Duser.language=en", "-verify", str(signed)], "jarsigner -verify"
    )
    if "jar verified." not in verdict:
        raise RuntimeError("jarsigner did not verify the signed bundle")


def check_bundle_entries(bundle: Path, assets: Path) -> None:
    """The libraries, their debug symbols, the licenses, and every committed asset are inside."""
    libraries = [name for name in release_package.APK_REQUIRED if name.startswith("lib/")]
    required = [f"base/{name}" for name in release_package.APK_REQUIRED]
    required += [f"{SYMBOLS_DIR}{Path(name).name}.dbg" for name in libraries]
    required += [
        f"base/assets/{path.relative_to(assets).as_posix()}"
        for path in sorted(assets.rglob("*"))
        if path.is_file()
    ]
    with zipfile.ZipFile(bundle) as archive:
        sizes = {info.filename: info.file_size for info in archive.infolist()}
    missing = [name for name in dict.fromkeys(required) if not sizes.get(name)]
    if missing:
        more = f" and {len(missing) - 3} more" if len(missing) > 3 else ""
        raise RuntimeError(f"bundle is missing: {', '.join(missing[:3])}{more}")


def check_manifest(xml: str, version: release.Version) -> None:
    root = ElementTree.fromstring(xml)
    application = root.find("application")
    if application is None:
        raise RuntimeError("no <application> in the bundle manifest")
    if application.get(f"{ANDROID_XML_NS}debuggable", "false") != "false":
        raise RuntimeError("the bundle is debuggable")
    expected = {
        "package": APPLICATION_ID,
        f"{ANDROID_XML_NS}versionName": version.name,
        f"{ANDROID_XML_NS}versionCode": str(version.code),
    }
    for attribute, value in expected.items():
        if root.get(attribute) != value:
            name = attribute.removeprefix(ANDROID_XML_NS)
            raise RuntimeError(f"bundle {name} is {root.get(attribute)}, not {value}")


def check_bundle(
    bundle: Path, version: release.Version, sdk: Path, cache: Path, payload: dict[str, Any]
) -> None:
    """Checks the bundle, then runs the APK checks on the universal APK made from it."""
    check_bundle_entries(bundle, release_package.build_notice.ASSETS_DIR)
    jar = cache / f"bundletool-all-{BUNDLETOOL_VERSION}.jar"
    if not jar.is_file():
        android.download(BUNDLETOOL_URL, BUNDLETOOL_SHA256, jar)
    bundletool = [java_tool("java"), "-jar", str(jar)]
    check_manifest(run_tool([*bundletool, "dump", "manifest", f"--bundle={bundle}"], "bundletool"), version)
    with tempfile.TemporaryDirectory() as tmp:
        apks = Path(tmp) / "universal.apks"
        run_tool(
            [*bundletool, "build-apks", "--mode=universal", f"--bundle={bundle}", f"--output={apks}"],
            "bundletool build-apks",
        )
        with zipfile.ZipFile(apks) as archive:
            apk = Path(archive.extract("universal.apk", tmp))
        error = apk_check.check_apk(apk, apk_check.find_zipalign(sdk), payload)
        if error:
            raise RuntimeError(error)
        release_package.check_apk_contents(apk)


def finish_bundle(
    unsigned: Path,
    version: release.Version,
    sdk: Path,
    cache: Path,
    signed: bool,
    payload: dict[str, Any],
) -> Path:
    """Puts the bundle under out/bundle/, signed when there is a key, and checks it."""
    output = common.OUT_DIR / "bundle"
    output.mkdir(parents=True, exist_ok=True)
    suffix = "" if signed else "-unsigned"
    bundle = output / f"spectrae-{version.name}-android-arm64-v8a{suffix}.aab"
    bundle.unlink(missing_ok=True)
    try:
        if signed:
            sign_bundle(unsigned, bundle, dict(os.environ))
        else:
            shutil.copy2(unsigned, bundle)
        check_bundle(bundle, version, sdk, cache, payload)
    except BaseException:
        # A bundle that failed a check must not be left around to upload.
        bundle.unlink(missing_ok=True)
        raise
    return bundle
