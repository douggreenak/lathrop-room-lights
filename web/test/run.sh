#!/bin/sh
# Runs web/index.html in headless Chrome against a simulated ESP32 (mock.js) and prints PASS/FAIL lines.
cd "$(dirname "$0")" || exit 1
T=$(mktemp -d); python3 - "$T" <<'PY'
import sys
d=sys.argv[1]; h=open('../index.html').read()
h=h.replace('<head>','<head><script>'+open('mock.js').read()+'</script>',1)
h=h.replace('</body>','<script>'+open('test.js').read()+'</script></body>')
open(d+'/harness.html','w').write(h)
PY
"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless=new --disable-gpu --no-sandbox --virtual-time-budget=40000 --dump-dom "file://$T/harness.html" 2>/dev/null > "$T/dom.html"
python3 - "$T/dom.html" <<'PY'
import sys,re,html
t=open(sys.argv[1]).read()
g=[m for m in re.findall(r'<pre id="RESULT">(.*?)</pre>',t,re.S) if m.startswith(('PASS','FAIL','ERROR'))]
print(html.unescape(g[-1]) if g else 'NO RESULT')
PY
