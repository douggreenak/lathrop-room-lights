(async()=>{
  const sleep=ms=>new Promise(r=>setTimeout(r,ms)); const R=[]; const ok=(n,c)=>R.push((c?'PASS ':'FAIL ')+n);
  const $=id=>document.getElementById(id);
  const type=(el,v,ev='input')=>{el.value=v; el.dispatchEvent(new Event(ev,{bubbles:true}));};
  const row=i=>document.querySelector('.prow[data-i="'+i+'"]');
  const fill=(i,n,s,e)=>{type(row(i).querySelector('.in-name'),n);type(row(i).querySelector('.in-start'),s);type(row(i).querySelector('.in-end'),e);};
  try{
    ok('no Web Serial warning', $('warn').hidden===true);
    $('connectBtn').click(); await sleep(4000);
    ok('shows Connected', $('connLabel').textContent==='Connected' && $('connectBtn').textContent==='Disconnect');
    ok('pushed computer clock on connect', window.__dev.clock>1700000000);
    ok('hero shows period + minutes', $('sPeriod').textContent==='P2' && $('sLeft').textContent==='40');
    ok('mode tiles enabled when connected', !document.querySelector('#modes .tile').disabled);
    ok('Normal tile selected', document.querySelector('#modes .tile[data-m="w"]').getAttribute('aria-pressed')==='true');
    ok('save bar hidden when nothing changed', !$('saveBar').classList.contains('show'));
    $('tab-schedule').click();
    ok('schedule tab shown', !$('view-schedule').hidden && $('view-control').hidden);
    document.querySelector('#dayChips .fchip[data-day="MonFri"]').click();
    $('addPeriod').click(); $('addPeriod').click();
    fill(0,'P1','08:00','08:50'); fill(1,'P2','08:55','09:45');
    ok('edits show the save bar', $('saveBar').classList.contains('show'));
    $('upload').click(); await sleep(600);
    ok('valid schedule accepted', /saved/.test($('msgText').textContent) && window.__dev.cfg && window.__dev.cfg.days.MonFri.length===2);
    ok('device got correct data', JSON.stringify(window.__dev.cfg.days.MonFri[1])==='["P2","08:55","09:45"]');
    ok('save bar hides after send', !$('saveBar').classList.contains('show'));
    fill(1,'P2','09:45','08:55'); $('upload').click(); await sleep(400);
    ok('end-before-start blocked + inline error', $('msg').classList.contains('bad') && /after the start/.test(document.querySelector('.prow .err')?.textContent||'') );
    fill(1,'P2','08:30','09:45'); $('upload').click(); await sleep(400);
    ok('overlap blocked', /Overlaps/.test(document.querySelector('.prow[data-i="1"] .err')?.textContent||''));
    fill(1,'P2','08:55','09:45');
    $('tab-control').click();
    document.querySelector('#modes .tile[data-m="s"]').click(); await sleep(400);
    ok('Green sent to device', window.__dev.mode==='s');
    document.querySelector('#overrideChips .fchip[data-day="Short"]').click(); await sleep(400);
    ok('day override sent', window.__dev.day==='Short');
    await sleep(1500);
    ok('status shows mode + manual day', $('sMode').textContent==='Green' && /manual/.test($('sDay').textContent));
    // new day type dialog
    $('tab-schedule').click(); $('dayChips').querySelector('#newDayBtn').click();
    $('newName').value='Assembly'; $('newOk').click(); await sleep(300);
    ok('new day type created', !!window.__dev && document.querySelector('#dayChips .fchip[data-day="Assembly"]') );
    $('download').click(); await sleep(500);
    ok('revert reloads device schedule', !document.querySelector('#dayChips .fchip[data-day="Assembly"]') && /loaded/.test($('msgText').textContent));
    $('connectBtn').click(); await sleep(300);
    ok('disconnect works', $('connLabel').textContent==='Not connected');
  }catch(e){R.push('ERROR '+e.message);}
  document.body.insertAdjacentHTML('beforeend','<pre id="RESULT">'+R.join('\n')+'</pre>');
})();
