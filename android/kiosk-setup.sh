#!/bin/sh
# Turns a phone into a dedicated Room Lights controller: opens the app at boot, locks the phone to it,
# never sleeps while charging, no lock screen, joins the LathropLights Wi-Fi by itself.
#
# Needs: USB debugging on, the phone plugged in, and NO Google/other accounts on the phone
# (Settings > Accounts: remove them first, or factory-reset and skip account sign-in).
# Usage: ./kiosk-setup.sh [--strip]    (--strip also uninstalls the other apps for this user)
set -e
cd "$(dirname "$0")"
ADB="${ANDROID_HOME:-$HOME/Library/Android/sdk}/platform-tools/adb"
[ -x "$ADB" ] || ADB=adb
APP=com.lathrop.roomlights
$ADB install -r RoomLights.apk
$ADB shell settings put global stay_on_while_plugged_in 7      # also set by the app once it is device owner
$ADB shell dpm set-device-owner $APP/.AdminReceiver
$ADB shell cmd package set-home-activity $APP/.HomeAlias || true
$ADB shell svc bluetooth enable || true                 # Bluetooth backup link to the controller
# Never sleep, no lock screen (the app also keeps the screen on by itself).
$ADB shell settings put system screen_off_timeout 2147483647 || true
$ADB shell locksettings set-disabled true || true
$ADB shell settings put secure lockscreen.disabled 1 || true
if [ "$1" = "--strip" ]; then
  # Optional: remove every other app with a launcher icon for this user (reversible: "adb shell cmd package install-existing <pkg>", or a factory reset).
  for P in $($ADB shell cmd package query-activities --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER | grep '/' | cut -d/ -f1 | sort -u | tr -d '\r'); do
    case "$P" in $APP|com.android.settings|com.android.documentsui|com.google.android.documentsui|com.google.android.webview|com.android.webview|com.android.chrome|com.android.systemui|com.android.bluetooth|android) ;; *) $ADB shell pm uninstall -k --user 0 "$P" >/dev/null 2>&1 && echo "removed $P";; esac
  done
fi
$ADB shell am start -n $APP/.MainActivity
echo "The app also hides every other app by itself once it is device owner (--strip also removes them). Done. The phone is now locked to Room Lights. To undo: use the \"Return to normal launcher\" button (Setup tab, or the connection screens), or tap the top-left corner 7 times quickly."
