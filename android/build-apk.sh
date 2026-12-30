#!/usr/bin/env bash
# usage: ANDROID_HOME=sdk android/build-apk.sh [output folder]
# needs a JDK, the NDK, CMake and third_party/SDL
# optional: ABIS, KEYSTORE, KEYSTORE_PASS (as apksigner's --ks-pass)
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "${1:-$root/build-android}"
out=$(cd "${1:-$root/build-android}" && pwd)
sdl=$root/third_party/SDL/android-project/app/src/main/java
sdk=${ANDROID_HOME:?set ANDROID_HOME to the Android SDK}
newest() { ls -d "$1"/*/ 2>/dev/null | sort -V | tail -1 | sed 's|/$||'; }
tools=$(newest "$sdk/build-tools")
ndk=${ANDROID_NDK_HOME:-$(newest "$sdk/ndk")}
platform=$(newest "$sdk/platforms")/android.jar
min=21 target=35
version=$(sed -n 's/^project(.* VERSION \([0-9.]*\) .*/\1/p' "$root/CMakeLists.txt")
IFS=. read -r major minor patch <<< "$version"
apk=$out/wd2009-player-$version.apk
[ -d "$sdl" ] || { echo "SDL's source is missing from third_party/SDL"; exit 1; }
for f in "$tools/aapt2" "$ndk/build/cmake/android.toolchain.cmake" "$platform"; do
  [ -e "$f" ] || { echo "not found in the SDK: $f"; exit 1; }
done
cmake=$(command -v cmake || echo "$(newest "$sdk/cmake")/bin/cmake")
ninja=$(command -v ninja || echo "$(newest "$sdk/cmake")/bin/ninja")

rm -rf "$out/apk"
mkdir -p "$out/apk/classes" "$out/apk/dex"
for abi in ${ABIS:-arm64-v8a armeabi-v7a x86_64}; do
  "$cmake" -S "$root" -B "$out/$abi" -G Ninja -DCMAKE_MAKE_PROGRAM="$ninja" \
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-$min -DCMAKE_BUILD_TYPE=Release
  "$cmake" --build "$out/$abi"
  mkdir -p "$out/apk/lib/$abi"
  find "$out/$abi" -name 'lib*.so' -type f -exec cp {} "$out/apk/lib/$abi/" \;
  "$(newest "$ndk/toolchains/llvm/prebuilt")/bin/llvm-strip" "$out/apk/lib/$abi"/*.so
done

find "$sdl" -name '*.java' > "$out/apk/sources"
javac -nowarn -Xlint:none -source 8 -target 8 -bootclasspath "$platform" -d "$out/apk/classes" \
  "@$out/apk/sources" 2> "$out/apk/javac.log" || { cat "$out/apk/javac.log"; exit 1; }
find "$out/apk/classes" -name '*.class' > "$out/apk/classes.txt"
"$tools/d8" --release --min-api $min --lib "$platform" --output "$out/apk/dex" "@$out/apk/classes.txt"

"$tools/aapt2" compile --dir "$root/android/res" -o "$out/apk/res.zip"
mkdir -p "$out/apk/assets"
cp -R "$root/LICENSE.md" "$root/NOTICE.md" "$root/licenses" "$out/apk/assets/"
"$tools/aapt2" link -I "$platform" --manifest "$root/android/AndroidManifest.xml" \
  -A "$out/apk/assets" \
  --min-sdk-version $min --target-sdk-version $target \
  --version-code $((major * 10000 + minor * 100 + patch)) --version-name "$version" \
  -o "$out/apk/unaligned.apk" "$out/apk/res.zip"
(cd "$out/apk/dex" && zip -q "$out/apk/unaligned.apk" classes.dex)
(cd "$out/apk" && zip -q -0 -r unaligned.apk lib)
"$tools/zipalign" -f -P 16 4 "$out/apk/unaligned.apk" "$out/apk/aligned.apk"

key=${KEYSTORE:-$out/debug.keystore}
if [ ! -e "$key" ]; then
  keytool -genkeypair -keystore "$key" -storepass android -alias debug -keyalg RSA \
    -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US" 2>/dev/null
fi
"$tools/apksigner" sign --ks "$key" --ks-pass "${KEYSTORE_PASS:-pass:android}" \
  --out "$apk" "$out/apk/aligned.apk"
"$tools/apksigner" verify "$apk"
ls -l "$apk"
