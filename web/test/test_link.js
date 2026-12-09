// Wi-Fi + Bluetooth link switching (Android app). Runs with mock.js + mock_link.js, page served over http.
(async()=>{
  const sleep=ms=>new Promise(r=>setTimeout(r,ms)); const R=[]; const ok=(n,c)=>R.push((c?'PASS ':'FAIL ')+n);
  const $=id=>document.getElementById(id); const D=window.__dev; const label=()=>$('connLabel').textContent;
  const lastVia=()=>D.via[D.via.length-1]||'';
  try{
    await sleep(3000);
    ok('connects over Wi-Fi first', label()==='Connected' && D.linkUp===true && D.via.includes('ws:PING'));
    ok('app learns the controller Bluetooth address', D.addr==='aa:bb:cc:dd:ee:ff');
    $('tab-setup').click();
    ok('setup card: Wi-Fi in use, names shown', /in use/.test($('wifiState').textContent) && /LathropLights/.test($('wifiName').textContent) && /LathropLights · AA:BB:CC:DD:EE:FF/.test($('bleName').textContent));
    ok('setup card: controller health shown', /running for 1 h 2 min · last start: power on · Wi-Fi channel 1 · 1 device on its Wi-Fi · started 5 times/.test($('ctrlNote').textContent) && !$('ctrlNote').classList.contains('bad'));
    D.reset='brownout'; await sleep(1500);
    ok('setup card: brownout flagged with advice', /2 from weak power/.test($('ctrlNote').textContent) && /stronger USB adapter/.test($('ctrlNote').textContent) && $('ctrlNote').classList.contains('bad'));
    D.reset='';
    ok('clock choice shown in the app, push by default', !$('clockModeRow').hidden && $('clockMode').value==='push' && !$('pullClock').hidden);
    D.skew=-30; const before=D.phoneSet; $('clockMode').value='pull'; $('clockMode').dispatchEvent(new Event('change')); await sleep(800);
    ok('pull: phone clock set from the controller', localStorage.getItem('clockMode')==='pull' && D.phoneSet!==before && Math.abs(D.phoneSet-(Date.now()-30000))<1500);
    D.notOwner=true; $('pullClock').click(); await sleep(800);
    ok('pull without kiosk mode explains why', /kiosk-mode/.test((window.lastSay||{}).text) && (window.lastSay||{}).kind==='bad');
    D.notOwner=false; D.skew=0;
    $('clockMode').value='push'; $('clockMode').dispatchEvent(new Event('change')); await sleep(500);
    ok('back to push restores the phone’s automatic time', D.autoTime===true && localStorage.getItem('clockMode')==='push');
    D.bleOn(); await sleep(4000);
    ok('setup card: both links', $('linkSummary').textContent==='Wi-Fi + Bluetooth' && /standby/.test($('bleState').textContent) && $('lnkBle').classList.contains('standby'));
    ok('stays on Wi-Fi while it works', label()==='Connected' && lastVia().startsWith('ws:') && !D.via.some(v=>v.startsWith('ble:')));
    cfg.days.MonFri[0][0]='Unsaved'; renderAll();   // an edit not yet sent
    D.killWs(); await sleep(1500);
    ok('Wi-Fi loss switches to Bluetooth', label()==='Connected · Bluetooth' && D.linkUp===true && D.via.includes('ble:PING'));
    ok('setup card: Bluetooth only', $('linkSummary').textContent==='Bluetooth only' && /in use/.test($('bleState').textContent) && /using Bluetooth/.test($('wifiState').textContent));
    ok('unsaved edits kept across the switch', cfg.days.MonFri[0][0]==='Unsaved' && $('saveBar').classList.contains('show'));
    document.querySelector('#modes .tile[data-m="s"]').click(); await sleep(800);
    ok('mode change goes over Bluetooth', D.mode==='s' && D.via.includes('ble:MODE'));
    $('upload').click(); await sleep(1500);
    ok('schedule send works over Bluetooth', D.cfg && D.cfg.days.MonFri[0][0]==='Unsaved' && D.via.includes('ble:SET'));
    await sleep(2000);
    ok('status keeps polling over Bluetooth', lastVia()==='ble:STATUS' && $('sMode').textContent==='Green');
    D.wsUp=true; window.appNetChanged(); await sleep(1500);
    ok('moves back to Wi-Fi when it returns', label()==='Connected' && lastVia().startsWith('ws:'));
    D.killWs(); D.bleOff(); await sleep(1500);
    ok('both links down: shows not connected and tells the app', label()==='Connecting…' && D.linkUp===false);
    ok('setup card: nothing connected', $('linkSummary').textContent==='Not connected' && !$('lnkWifi').classList.contains('on') && !$('lnkBle').classList.contains('on'));
    D.bleOn(); await sleep(4000);
    ok('Bluetooth alone reconnects', label()==='Connected · Bluetooth' && D.linkUp===true);
    D.clock=null; await sleep(12000);
    ok('clock re-sent after the controller lost it', D.clock>1700000000);
    D.bleMute=true; await sleep(13000);
    ok('silent Bluetooth link is reset', D.resets>0);
  }catch(e){R.push('ERROR '+e.message);}
  document.body.insertAdjacentHTML('beforeend','<pre id="RESULT">'+R.join('\n')+'</pre>');
})();
