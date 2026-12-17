#!/usr/bin/env python3
"""
Builds and signs android/YarisGPS.apk directly using Android SDK build-tools
and Android Studio's JBR (zero Gradle downloads required).
"""

import os
import shutil
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ANDROID_DIR = os.path.join(ROOT, "android")
BUILD_DIR = os.path.join(ANDROID_DIR, "build")

SDK_DIR = os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk")
BUILD_TOOLS = os.path.join(SDK_DIR, "build-tools", "36.0.0")
ANDROID_JAR = os.path.join(SDK_DIR, "platforms", "android-34", "android.jar")
JBR_BIN = r"C:\Program Files\Android\Android Studio\jbr\bin"

AAPT2 = os.path.join(BUILD_TOOLS, "aapt2.exe")
D8 = os.path.join(BUILD_TOOLS, "d8.bat")
ZIPALIGN = os.path.join(BUILD_TOOLS, "zipalign.exe")
APKSIGNER = os.path.join(BUILD_TOOLS, "apksigner.bat")
JAVAC = os.path.join(JBR_BIN, "javac.exe")
KEYTOOL = os.path.join(JBR_BIN, "keytool.exe")


def run(cmd, env=None):
    print("+", " ".join(cmd), flush=True)
    res = subprocess.run(cmd, env=env)
    if res.returncode != 0:
        sys.exit(res.returncode)


def main():
    for path in (ANDROID_JAR, AAPT2, D8, ZIPALIGN, APKSIGNER, JAVAC, KEYTOOL):
        if not os.path.exists(path):
            raise FileNotFoundError(f"Missing required Android build tool: {path}")

    env = os.environ.copy()
    env["JAVA_HOME"] = os.path.dirname(JBR_BIN)
    env["PATH"] = JBR_BIN + os.pathsep + env.get("PATH", "")

    if os.path.exists(BUILD_DIR):
        shutil.rmtree(BUILD_DIR)
    gen_dir = os.path.join(BUILD_DIR, "gen")
    obj_dir = os.path.join(BUILD_DIR, "obj")
    res_flat_dir = os.path.join(BUILD_DIR, "res_flat")
    dex_dir = os.path.join(BUILD_DIR, "dex")
    for d in (gen_dir, obj_dir, res_flat_dir, dex_dir):
        os.makedirs(d, exist_ok=True)

    # 1. Compile XML resources with aapt2
    res_zip = os.path.join(res_flat_dir, "res.zip")
    run([AAPT2, "compile", "--dir", os.path.join(ANDROID_DIR, "res"), "-o", res_zip], env)

    # 2. Link manifest + resources into base APK and generate R.java
    base_apk = os.path.join(BUILD_DIR, "base.apk")
    run([
        AAPT2, "link",
        "-I", ANDROID_JAR,
        "--manifest", os.path.join(ANDROID_DIR, "AndroidManifest.xml"),
        "--java", gen_dir,
        "--min-sdk-version", "23",
        "--target-sdk-version", "33",
        "-o", base_apk,
        res_zip,
    ], env)

    # 3. Compile Java sources (targeting Java 8 bytecode for Android 6+ compatibility)
    java_files = []
    for base in (os.path.join(ANDROID_DIR, "src"), gen_dir):
        for dp, _, fns in os.walk(base):
            for fn in fns:
                if fn.endswith(".java"):
                    java_files.append(os.path.join(dp, fn))

    run([
        JAVAC,
        "--release", "8",
        "-classpath", ANDROID_JAR,
        "-d", obj_dir,
        *java_files,
    ], env)

    # 4. Convert .class files to classes.dex using d8
    class_files = []
    for dp, _, fns in os.walk(obj_dir):
        for fn in fns:
            if fn.endswith(".class"):
                class_files.append(os.path.join(dp, fn))

    run([
        D8,
        "--min-api", "23",
        "--lib", ANDROID_JAR,
        "--output", dex_dir,
        *class_files,
    ], env)

    # 5. Add classes.dex into APK
    unaligned_apk = os.path.join(BUILD_DIR, "unaligned.apk")
    shutil.copyfile(base_apk, unaligned_apk)
    with zipfile.ZipFile(unaligned_apk, "a", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.write(os.path.join(dex_dir, "classes.dex"), "classes.dex")

    # 6. Zipalign
    aligned_apk = os.path.join(BUILD_DIR, "aligned.apk")
    run([ZIPALIGN, "-f", "4", unaligned_apk, aligned_apk], env)

    # 7. Generate local signing keystore once (kept in android/yarisgps.keystore)
    keystore = os.path.join(ANDROID_DIR, "yarisgps.keystore")
    if not os.path.exists(keystore):
        run([
            KEYTOOL, "-genkeypair", "-v",
            "-keystore", keystore,
            "-alias", "yarisgps",
            "-keyalg", "RSA", "-keysize", "2048",
            "-validity", "10000",
            "-storepass", "yarisds123",
            "-keypass", "yarisds123",
            "-dname", "CN=YarisDS, OU=YarisGPS, O=YarisDS, L=Valencia, C=VE",
        ], env)

    # 8. Sign APK (v1 + v2 for Android 6..14 compatibility)
    final_apk = os.path.join(ANDROID_DIR, "YarisGPS.apk")
    run([
        APKSIGNER, "sign",
        "--ks", keystore,
        "--ks-key-alias", "yarisgps",
        "--ks-pass", "pass:yarisds123",
        "--key-pass", "pass:yarisds123",
        "--v1-signing-enabled", "true",
        "--v2-signing-enabled", "true",
        "--out", final_apk,
        aligned_apk,
    ], env)

    # 9. Verify signature
    run([APKSIGNER, "verify", "--verbose", final_apk], env)
    print(f"\nSUCCESS: {final_apk} ({os.path.getsize(final_apk)/1024:.1f} KB)")


if __name__ == "__main__":
    main()
