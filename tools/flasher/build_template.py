"""Prepare apk_template/ (run by build_exe.ps1, needs JDK 17+ and the Android SDK).

Outputs: classes.dex, aapt2.exe, framework.apk (resource table of android.jar),
AndroidManifest.xml (template), icon.png (default launcher icon).
Then builds a test APK and checks it with the SDK's apksigner.
"""
from __future__ import annotations

import glob
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "apk_template")
PLATFORM = 35


def find_sdk() -> str:
    cands = [os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT"),
             os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk"), r"D:\Sdk", r"C:\Android\Sdk"]
    for c in cands:
        if c and os.path.isdir(os.path.join(c, "build-tools")):
            return c
    sys.exit("Android SDK not found – set ANDROID_HOME (build_exe.ps1 can install it)")


def find_java_bin() -> str:
    cands = [os.environ.get("JAVA_HOME"), r"C:\Program Files\Android\Android Studio\jbr"]
    cands += glob.glob(r"C:\Program Files\Eclipse Adoptium\jdk-*") + glob.glob(r"C:\Program Files\Microsoft\jdk-*")
    for c in cands:
        if c and os.path.isfile(os.path.join(c, "bin", "javac.exe")):
            return os.path.join(c, "bin")
    sys.exit("JDK (javac) not found – set JAVA_HOME (build_exe.ps1 can install it)")


def ver(s: str):
    return tuple(int(x) for x in s.split(".") if x.isdigit())


def run(cmd, **kw):
    print(">", " ".join(f'"{c}"' if " " in c else c for c in cmd))
    subprocess.run(cmd, check=True, **kw)


def default_icon(path: str):
    from PIL import Image, ImageDraw
    n = 512
    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle((0, 0, n - 1, n - 1), radius=112, fill=(16, 185, 129, 255))
    c, r, w = n // 2, 150, 34
    d.arc((c - r, c - r + 20, c + r, c + r + 20), start=-60, end=240, fill="white", width=w)
    d.rounded_rectangle((c - w // 2, c - r - 10, c + w // 2, c + 20), radius=w // 2, fill="white")
    img.save(path)


def main():
    sdk, jbin = find_sdk(), find_java_bin()
    bt = max(os.listdir(os.path.join(sdk, "build-tools")), key=ver)
    btd = os.path.join(sdk, "build-tools", bt)
    jar = os.path.join(sdk, "platforms", f"android-{PLATFORM}", "android.jar")
    if not os.path.isfile(jar):
        sys.exit(f"platform android-{PLATFORM} missing – install it with sdkmanager \"platforms;android-{PLATFORM}\"")
    print(f"SDK {sdk}  build-tools {bt}  JDK {jbin}")
    # replace files one by one: Windows (antivirus / indexer) often locks the folder itself
    os.makedirs(OUT, exist_ok=True)
    for f in os.listdir(OUT):
        try:
            os.remove(os.path.join(OUT, f))
        except OSError as e:
            print(f"warning: could not remove {f}: {e}")
    env = {**os.environ, "JAVA_HOME": os.path.dirname(jbin), "PATH": jbin + os.pathsep + os.environ["PATH"]}

    with tempfile.TemporaryDirectory() as tmp:
        cls = os.path.join(tmp, "classes")
        srcs = glob.glob(os.path.join(HERE, "android_app", "src", "**", "*.java"), recursive=True)
        run([os.path.join(jbin, "javac.exe"), "-source", "8", "-target", "8", "-nowarn", "-Xlint:-options",
             "-bootclasspath", jar, "-d", cls] + srcs, env=env)
        classes = glob.glob(os.path.join(cls, "**", "*.class"), recursive=True)
        run([os.path.join(btd, "d8.bat"), "--release", "--min-api", "24", "--lib", jar, "--output", tmp] + classes, env=env)
        shutil.copy(os.path.join(tmp, "classes.dex"), OUT)

    with zipfile.ZipFile(jar) as zin, zipfile.ZipFile(os.path.join(OUT, "framework.apk"), "w", zipfile.ZIP_DEFLATED) as zout:
        for n in ("resources.arsc", "AndroidManifest.xml"):
            zout.writestr(n, zin.read(n))
    shutil.copy(os.path.join(btd, "aapt2.exe"), OUT)
    for dll in glob.glob(os.path.join(btd, "libwinpthread*.dll")):
        shutil.copy(dll, OUT)
    shutil.copy(os.path.join(HERE, "android_app", "AndroidManifest.xml"), OUT)
    default_icon(os.path.join(OUT, "icon.png"))

    # ---- end-to-end check with the real Android tools
    sys.path.insert(0, HERE)
    import apkbuilder
    test = os.path.join(tempfile.gettempdir(), "relayhub-template-test.apk")
    apkbuilder.build_apk("https://example.com/", "RelayHub Test", "com.relayhub.web.test", None, 1, test)
    run([os.path.join(btd, "apksigner.bat"), "verify", "--verbose", "--min-sdk-version", "24", test], env=env)
    out = subprocess.run([os.path.join(btd, "aapt2.exe"), "dump", "badging", test], capture_output=True, text=True).stdout
    print("\n".join(l for l in out.splitlines() if l.startswith(("package:", "application-label:", "sdkVersion", "targetSdk", "launchable"))))
    print("apk_template OK")


if __name__ == "__main__":
    main()
