#!/bin/sh
# Build with the installed SDK. No network, Gradle daemon, or release credentials.
set -eu
cd "$(dirname "$0")"
sdk=${ANDROID_HOME:-"$HOME/Android/Sdk"}
tools="$sdk/build-tools/${BUILD_TOOLS:-36.0.0}"
ndk=${ANDROID_NDK_HOME:-"$sdk/ndk/27.1.12297006"}
platform=${ANDROID_PLATFORM:-android-35}
# A newer platform compiles the same sources. The target SDK stays at 35.
[ -n "${ANDROID_PLATFORM:-}" ] || [ -f "$sdk/platforms/$platform/android.jar" ] || platform=android-36
android="$sdk/platforms/$platform/android.jar"
out="$PWD/../../build/android"
mkdir -p "$out/classes" "$out/dex"
"$tools/aapt2" compile --dir src/main/res -o "$out/resources.zip"
"$tools/aapt2" link -I "$android" --min-sdk-version 29 --target-sdk-version 35 \
    --version-code 5 --version-name 0.5 --debug-mode --manifest src/main/AndroidManifest.xml \
    --java "$out/generated" -o "$out/base.apk" "$out/resources.zip"
javac --release 17 -classpath "$android" -d "$out/classes" src/main/java/org/shatter/link/*.java "$out/generated/org/shatter/link/R.java"
"$tools/d8" --lib "$android" --min-api 29 --output "$out/dex" "$out"/classes/org/shatter/link/*.class
for arch in arm64-v8a:aarch64 x86_64:x86_64; do
    mkdir -p "$out/lib/${arch%:*}"
    "$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/${arch#*:}-linux-android29-clang++" \
        -std=c++17 -static-libstdc++ -Wl,-z,max-page-size=16384 -O2 -fPIC -shared link.cpp -o "$out/lib/${arch%:*}/liblink.so"
done
cd "$out"
zip -q -0 base.apk lib/*/liblink.so
zip -q -j base.apk dex/classes.dex
"$tools/zipalign" -f -P 16 4 base.apk aligned.apk
if [ ! -f debug.jks ]; then
    keytool -genkeypair -alias debug -dname "CN=Shatter Debug" -keyalg RSA -validity 3650 \
        -keystore debug.jks -storepass android -keypass android
fi
"$tools/apksigner" sign --ks debug.jks --ks-pass pass:android --out ShatterLink-debug.apk aligned.apk
"$tools/apksigner" verify ShatterLink-debug.apk
echo "Built $out/ShatterLink-debug.apk"
