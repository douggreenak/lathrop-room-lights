#!/bin/sh
# Turns a phone into a dedicated Room Lights controller: opens the app at boot, locks the phone to it,
# never sleeps while charging, no lock screen, joins the LathropLights Wi-Fi by itself.
#
# Needs: USB debugging on, the phone plugged in, and NO Google/other accounts on the phone
# (Settings > Accounts: remove them first, or factory-reset and skip account sign-in). Usage: ./kiosk-setup.sh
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
$ADB shell am start -n $APP/.MainActivity
echo "Done. The phone is now locked to Room Lights. To undo: use the \"Return to normal launcher\" button (Setup tab, or the connection screens), or tap the top-left corner 7 times quickly."
