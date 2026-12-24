#!/usr/bin/env bash
# Build SMT1FusionCalculator.apk at the repository root (Android 8.0 or newer), without Gradle.
# Needs what tools/fusion/build.sh needs for the data (disc/smt1_en.bin, Python, git), Python's Pillow, a JDK and the
# Android SDK with build-tools and a platform (API 35 or newer):  ANDROID_HOME=/path/to/sdk bash tools/fusion/android/build.sh
# The first build makes the signing key in cache/android. Keep that folder: an update signed with another key does not
# install over the old app. The .apk holds data from the disc, like the .exe: never publish it or commit it.
set -e
cd "$(dirname "$0")/../../.."
: "${ANDROID_HOME:?set ANDROID_HOME to the Android SDK folder}"
VERSION=1.0 CODE=1
A=tools/fusion/android; B=build/fusion/android; S=third_party/megaten-fusion-tool; K=cache/android
SDK=$(cygpath -m "$ANDROID_HOME" 2>/dev/null || echo "$ANDROID_HOME")
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1); JAR=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)/android.jar
[ -n "$JAVA_HOME" ] && export PATH="$(cygpath -u "$JAVA_HOME" 2>/dev/null || echo "$JAVA_HOME")/bin:$PATH"
rm -rf build/fusion/android; mkdir -p $B/assets $B/res $B/classes $B/gen $K

[ -d $S ] || git clone -q --depth 1 https://github.com/aqiu384/megaten-fusion-tool $S
python tools/fusion/extract.py disc/smt1_en.bin $S/src/app/smt1/data build/fusion/data.json
python tools/fusion/make_html.py build/fusion/data.json $B/assets/app.html --touch
python $A/make_icons.py $B/res

"$BT/aapt2" compile --dir $A/res -o $B/res1.zip
"$BT/aapt2" compile --dir $B/res -o $B/res2.zip
"$BT/aapt2" link -o $B/base.apk -I "$JAR" --manifest $A/AndroidManifest.xml --java $B/gen -A $B/assets \
  --min-sdk-version 26 --target-sdk-version 35 --version-code $CODE --version-name $VERSION $B/res1.zip $B/res2.zip
javac -nowarn -source 11 -target 11 -encoding utf8 -Xlint:-options -classpath "$JAR" -d $B/classes \
  $(find $A/src $B/gen -name '*.java')
java -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 26 --lib "$JAR" --output $B $(find $B/classes -name '*.class')
python -c "import zipfile;z=zipfile.ZipFile('$B/base.apk','a',zipfile.ZIP_DEFLATED);z.write('$B/classes.dex','classes.dex')"
"$BT/zipalign" -f 4 $B/base.apk $B/aligned.apk
if [ ! -s $K/fusion.jks ]; then
  python -c "import secrets;print(secrets.token_hex(16),end='')" > $K/fusion.pass
  keytool -genkeypair -keystore $K/fusion.jks -storepass:file $K/fusion.pass -alias fusion -keyalg RSA -keysize 3072 \
    -validity 20000 -dname "CN=SMT1 Fusion Calculator" 2>/dev/null
fi
java -jar "$BT/lib/apksigner.jar" sign --ks $K/fusion.jks --ks-pass file:$K/fusion.pass --out SMT1FusionCalculator.apk $B/aligned.apk
rm -f SMT1FusionCalculator.apk.idsig
java -jar "$BT/lib/apksigner.jar" verify --verbose SMT1FusionCalculator.apk | head -6
ls -la SMT1FusionCalculator.apk
