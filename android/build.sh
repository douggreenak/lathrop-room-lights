#!/bin/sh
# Builds RoomLights.apk with the Android SDK command-line tools only (no Gradle). Usage: ./build.sh
set -e
cd "$(dirname "$0")"
SDK="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)
PLAT=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)
export JAVA_HOME="${JAVA_HOME:-/Applications/Android Studio.app/Contents/jbr/Contents/Home}"
J="$JAVA_HOME/bin"
rm -rf build && mkdir -p build/classes
"$BT/aapt2" compile --dir res -o build/res.zip
# The control page ships inside the app (served to the WebView as http://192.168.4.1/), so it opens with no link.
mkdir -p build/assets/web
cp ../web/index.html ../web/manifest.webmanifest ../web/icon-192.png ../web/apple-touch-icon.png build/assets/web/
"$BT/aapt2" link -o build/base.apk -I "$PLAT/android.jar" --manifest AndroidManifest.xml --min-sdk-version 26 --target-sdk-version 35 build/res.zip -A build/assets
"$J/javac" --release 17 -classpath "$PLAT/android.jar" -d build/classes $(find src -name '*.java')
"$BT/d8" --release --lib "$PLAT/android.jar" --min-api 26 --output build $(find build/classes -name '*.class')
(cd build && cp base.apk unsigned.apk && zip -q -j unsigned.apk classes.dex)
"$BT/zipalign" -f 4 build/unsigned.apk build/aligned.apk
[ -f debug.keystore ] || "$J/keytool" -genkeypair -keystore debug.keystore -storepass android -keypass android -alias roomlights -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Room Lights" >/dev/null 2>&1
"$BT/apksigner" sign --ks debug.keystore --ks-pass pass:android --key-pass pass:android --out RoomLights.apk build/aligned.apk
echo "Built $(pwd)/RoomLights.apk"
