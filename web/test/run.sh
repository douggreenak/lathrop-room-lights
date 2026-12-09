#!/bin/sh
# Runs web/index.html in headless Chrome against a simulated ESP32 (mock.js) and prints PASS/FAIL lines.
cd "$(dirname "$0")" || exit 1
CHROME=${CHROME:-}
if [ -z "$CHROME" ]; then
  for c in "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" google-chrome chromium chromium-browser; do
    if [ -x "$c" ] || command -v "$c" >/dev/null 2>&1; then CHROME=$c; break; fi
  done
fi
[ -n "$CHROME" ] || { echo "No Chrome/Chromium found. Set CHROME=/path/to/chrome"; exit 1; }
T=$(mktemp -d "$HOME/lrl-test.XXXXXX"); trap 'rm -rf "$T"' EXIT; python3 - "$T" <<'PY'
import sys
d=sys.argv[1]; h=open('../index.html').read()
h=h.replace('<head>','<head><script>'+open('mock.js').read()+'</script>',1)
h=h.replace('</body>','<script>'+open('test.js').read()+'</script></body>')
open(d+'/harness.html','w').write(h)
PY
"$CHROME" --headless=new --disable-gpu --no-sandbox --use-gl=angle --use-angle=swiftshader --enable-unsafe-swiftshader --ignore-gpu-blocklist --virtual-time-budget=40000 --dump-dom "file://$T/harness.html" 2>"$T/chrome.log" > "$T/dom.html"
python3 - "$T/dom.html" <<'PY'
import sys,re,html
t=open(sys.argv[1]).read()
g=[m for m in re.findall(r'<pre id="RESULT">(.*?)</pre>',t,re.S) if m.startswith(('PASS','FAIL','ERROR'))]
print(html.unescape(g[-1]) if g else 'NO RESULT')
PY
# Second pass: the Android app's Wi-Fi + Bluetooth links. The page must be served over http (as in the app).
python3 - "$T" <<'PY'
import sys
d=sys.argv[1]; h=open('../index.html').read()
h=h.replace('<head>','<head><script>'+open('mock.js').read()+'</script><script>'+open('mock_link.js').read()+'</script>',1)
h=h.replace('</body>','<script>'+open('test_link.js').read()+'</script></body>')
open(d+'/link.html','w').write(h)
PY
PORT=$(python3 -c 'import socket;s=socket.socket();s.bind(("127.0.0.1",0));print(s.getsockname()[1])')
python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$T" >/dev/null 2>&1 & SRV=$!
sleep 1
"$CHROME" --headless=new --disable-gpu --no-sandbox --use-gl=angle --use-angle=swiftshader --enable-unsafe-swiftshader --ignore-gpu-blocklist --virtual-time-budget=90000 --dump-dom "http://127.0.0.1:$PORT/link.html" 2>>"$T/chrome.log" > "$T/link-dom.html"
kill $SRV 2>/dev/null; wait $SRV 2>/dev/null
python3 - "$T/link-dom.html" <<'PY'
import sys,re,html
t=open(sys.argv[1]).read()
g=[m for m in re.findall(r'<pre id="RESULT">(.*?)</pre>',t,re.S) if m.startswith(('PASS','FAIL','ERROR'))]
print(html.unescape(g[-1]) if g else 'NO RESULT (link test)')
PY
python3 colorscan.py
