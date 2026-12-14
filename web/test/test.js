(async()=>{
  const sleep=ms=>new Promise(r=>setTimeout(r,ms)); const R=[]; const ok=(n,c)=>R.push((c?'PASS ':'FAIL ')+n);
  const $=id=>document.getElementById(id);
  const type=(el,v,ev='input')=>{el.value=v; el.dispatchEvent(new Event(ev,{bubbles:true}));};
  const row=i=>document.querySelector('.prow[data-i="'+i+'"]');
  const fill=(i,n,s,e)=>{type(row(i).querySelector('.in-name'),n);type(row(i).querySelector('.in-start'),s);type(row(i).querySelector('.in-end'),e);};
  try{
    ok('no Web Serial warning', $('warn').hidden===true);
    ok('no connect button', !$('connectBtn'));
    $('conn').click(); await sleep(4000);
    ok('shows Connected', $('connLabel').textContent==='Connected');
    await sleep(600);
    ok('no clock choice on a computer (always push)', $('clockModeRow').hidden && $('pullClock').hidden);
    ok('setup card on a computer: USB connected, Wi-Fi/Bluetooth not used', !$('lnkUsb').hidden && $('linkSummary').textContent==='USB only' && /Not used/.test($('wifiState').textContent) && /Android app/.test($('bleState').textContent));
    ok('pushed computer clock on connect', window.__dev.clock>1700000000);
    ok('hero shows period + minutes', $('sPeriod').textContent==='P2' && $('sLeft').textContent==='40');
    ok('time check shows device seconds', /^\d{10} s$/.test($('devSecs').textContent));
    ok('time check shows controller time + seconds', $('espTime').textContent==='09:05:00' && /^\d{10} s$/.test($('espSecs').textContent) && /In step/.test($('timeDiff').textContent));
    window.__dev.skew=-42; await sleep(2500);
    ok('time check reports a slow controller', /4[123] seconds behind/.test($('timeDiff').textContent));
    window.__dev.skew=0;
    ok('mode tiles enabled when connected', !document.querySelector('#modes .tile').disabled);
    ok('Normal tile selected', document.querySelector('#modes .tile[data-m="w"]').getAttribute('aria-pressed')==='true');
    ok('save bar hidden when nothing changed', !$('saveBar').classList.contains('show'));
    // appearance: light/dark saved on the controller
    document.querySelector('#themeChips .fchip[data-theme="dark"]').click(); await sleep(500);
    ok('dark mode applied', document.documentElement.dataset.theme==='dark' && getComputedStyle(document.body).backgroundColor==='rgb(16, 20, 24)');
    ok('dark mode saved on the controller', window.__dev.theme==='dark');
    ok('dark chip pressed', document.querySelector('#themeChips .fchip[data-theme="dark"]').getAttribute('aria-pressed')==='true');
    document.querySelector('#themeChips .fchip[data-theme="light"]').click(); await sleep(500);
    ok('light mode applied and saved', document.documentElement.dataset.theme==='light' && window.__dev.theme==='light' && getComputedStyle(document.body).backgroundColor==='rgb(247, 249, 252)');
    window.__dev.theme='dark'; localStorage.removeItem('theme'); await sleep(1800);   // another phone chose dark: the controller's choice wins
    ok('follows the controller after a restart', document.documentElement.dataset.theme==='dark');
    document.querySelector('#themeChips .fchip[data-theme="light"]').click(); await sleep(500);
    $('tab-schedule').click();
    ok('schedule tab shown', !$('view-schedule').hidden && $('view-control').hidden);
    document.querySelector('#dayChips .fchip[data-day="MonFri"]').click();
    ok('default Mon/Fri is the Lathrop bell schedule', cfg.days.MonFri.length===6 && cfg.days.Tuesday.length===5 && cfg.days.Wednesday[0][0]==='Extension');
    cfg.days.MonFri=[]; renderAll();   // start the edit test from an empty day
    $('addPeriod').click(); $('addPeriod').click();
    fill(0,'P1','08:00','08:50'); fill(1,'P2','08:55','09:45');
    ok('edits show the save bar', $('saveBar').classList.contains('show'));
    $('upload').click(); await sleep(600);
    ok('valid schedule accepted', /saved/.test((window.lastSay||{}).text) && window.__dev.cfg && window.__dev.cfg.days.MonFri.length===2);
    ok('device got correct data', JSON.stringify(window.__dev.cfg.days.MonFri[1])==='["P2","08:55","09:45"]');
    ok('save bar hides after send', !$('saveBar').classList.contains('show'));
    fill(1,'P2','09:45','08:55'); $('upload').click(); await sleep(400);
    ok('end-before-start blocked + inline error', (window.lastSay||{}).kind==='bad' && /after the start/.test(document.querySelector('.prow .err')?.textContent||'') );
    fill(1,'P2','08:30','09:45'); $('upload').click(); await sleep(400);
    ok('overlap blocked', /Overlaps/.test(document.querySelector('.prow[data-i="1"] .err')?.textContent||''));
    fill(1,'P2','08:55','09:45');
    $('tab-control').click();
    document.querySelector('#modes .tile[data-m="s"]').click(); await sleep(400);
    ok('Green sent to device', window.__dev.mode==='s');
    document.querySelector('#overrideChips .fchip[data-day="EarlyOut"]').click(); await sleep(400);
    ok('day override sent', window.__dev.day==='EarlyOut');
    await sleep(1500);
    ok('status shows mode + manual day', $('sMode').textContent==='Green' && /manual/.test($('sDay').textContent));
    // new day type dialog
    $('tab-schedule').click(); $('dayChips').querySelector('#newDayBtn').click();
    $('newName').value='Assembly'; $('newOk').click(); await sleep(300);
    ok('new day type created', !!window.__dev && document.querySelector('#dayChips .fchip[data-day="Assembly"]') );
    $('download').click(); await sleep(500);
    ok('revert reloads device schedule', !document.querySelector('#dayChips .fchip[data-day="Assembly"]') && /loaded/.test((window.lastSay||{}).text));


    // ===== PLY reader =====
    const enc = new TextEncoder();
    const bin = (hdr, rows, fmt) => { const h = enc.encode(hdr), b = new ArrayBuffer(h.length + rows.length * 15), dv = new DataView(b); new Uint8Array(b).set(h, 0);
      rows.forEach((r, i) => { const o = h.length + i * 15; dv.setFloat32(o, r[0], true); dv.setFloat32(o + 4, r[1], true); dv.setFloat32(o + 8, r[2], true); dv.setUint8(o + 12, r[3]); dv.setUint8(o + 13, r[4]); dv.setUint8(o + 14, r[5]); }); return b; };
    const rows = Array.from({ length: 50 }, (_, i) => [i, i * 2, i * 3, 10 + i, 20, 30]);
    const hb = 'ply\nformat binary_little_endian 1.0\ncomment made by test\nelement vertex 50\nproperty float x\nproperty float y\nproperty float z\nproperty uchar red\nproperty uchar green\nproperty uchar blue\nelement face 0\nproperty list uchar int vertex_indices\nend_header\n';
    const pb = parsePLY(bin(hb, rows)); ok('binary PLY: count, xyz, color', pb.n === 50 && pb.pos[3 * 7 + 1] === 14 && pb.col[3 * 7] === 17 && !pb.plain);
    const pa = parsePLY(enc.encode('ply\nformat ascii 1.0\nelement vertex 12\nproperty float x\nproperty float y\nproperty float z\nend_header\n' + Array.from({ length: 12 }, (_, i) => `${i} 1 2`).join('\n') + '\n').buffer);
    ok('ascii PLY without colors loads (shaded by height)', pa.n === 12 && pa.plain && pa.pos[3 * 5] === 5);
    let bad = ''; try { parsePLY(enc.encode('hello world').buffer); } catch (e) { bad = e.message; } ok('non-PLY rejected with a plain message', /not a PLY/.test(bad));
    bad = ''; try { parsePLY(bin(hb, rows).slice(0, 300)); } catch (e) { bad = e.message; } ok('truncated PLY rejected', /cut short|too few/.test(bad));
    // ===== Room tab =====
    $('tab-room').click(); await sleep(300);
    ok('room tab shown', !$('view-room').hidden && $('view-control').hidden);
    ok('placing disabled with no model', $('placeBtn').disabled && !$('vempty').hidden);
    $('sampleRoom').click(); await sleep(2500);
    ok('sample room loaded', M.n > 50000 && $('vempty').hidden && /points/.test($('modelInfo').textContent));
    const cnv = document.createElement('canvas'); cnv.width = $('gl').width; cnv.height = $('gl').height; cnv.getContext('2d').drawImage($('gl'), 0, 0);
    const px = cnv.getContext('2d').getImageData(0, 0, cnv.width, cnv.height).data; let lit = 0; for (let i = 0; i < px.length; i += 4) if (px[i] + px[i+1] + px[i+2] > 150) lit++;
    ok('3D view actually draws the model', lit > cnv.width * cnv.height * 0.03);
    const ov = $('ov'), rc = ov.getBoundingClientRect();
    const ptr = (t, x, y) => ov.dispatchEvent(new PointerEvent(t, { pointerId:1, bubbles:true, clientX:rc.left + x, clientY:rc.top + y, button:0, buttons:t === 'pointerup' ? 0 : 1 }));
    const click = (x, y) => { ptr('pointerdown', x, y); ptr('pointerup', x, y); };
    $('placeBtn').click(); ok('place mode on', !$('vhint').hidden);
    click(rc.width * .5, rc.height * .45); click(rc.width * .35, rc.height * .5); click(rc.width * .65, rc.height * .55); await sleep(300);
    ok('three lights placed by clicking the model', cfg.room.lights.length === 3 && document.querySelectorAll('#lightList .lrow').length === 3);
    ok('placed lights sit on the model (inside the room box)', cfg.room.lights.every(l => Math.abs(l.x) < 3.6 && l.y > -.1 && l.y < 2.8 && Math.abs(l.z) < 4.6));
    $('placeBtn').click(); ok('place mode off', $('vhint').hidden);
    const rowOf = i => document.querySelectorAll('#lightList .lrow')[i];
    const pick = (i, v) => { const s = rowOf(i).querySelector('.in-lout'); s.value = v; s.dispatchEvent(new Event('input', { bubbles:true })); };
    const setNum = (i, cls, v) => type(rowOf(i).querySelector(cls), v);
    ok('new lights start unmapped with a warning', /Not mapped/.test(rowOf(0).querySelector('.warn').textContent) && rowOf(0).querySelector('.ltest').disabled);
    pick(0, 'o1'); pick(1, 'o1'); pick(2, 'o2');
    ok('next free pixel is suggested', cfg.room.lights[0].start === 0 && cfg.room.lights[1].start === 1 && cfg.room.lights[2].start === 0);
    setNum(0, '.in-lcount', '4'); setNum(1, '.in-lstart', '2');
    ok('overlapping pixel ranges flagged', /same pixels/.test(rowOf(1).querySelector('.err').textContent));
    $('upload').click(); await sleep(400);
    ok('send blocked while the mapping overlaps', (window.lastSay||{}).kind==='bad' && /Room/.test((window.lastSay||{}).text));
    setNum(1, '.in-lstart', '4'); setNum(1, '.in-lname', 'Front left');
    ok('overlap clears when fixed', rowOf(1).querySelector('.err').textContent === '');
    $('tab-room').click();
    $('upload').click(); await sleep(600);
    const dl = window.__dev.cfg.room;
    ok('mapping reached the device', /saved/.test((window.lastSay||{}).text) && dl.lights.length === 3 && dl.lights[0].out === 'o1' && dl.lights[1].start === 4 && dl.lights[1].name === 'Front left' && dl.lights[2].out === 'o2');
    ok('device got output pins', dl.outputs.find(o => o.id === 'o1').data === 2 && dl.perLight === false);
    rowOf(0).querySelector('.ltest').click(); await sleep(500);
    ok('test says per-light is off', /Per-light output is off/.test((window.lastSay||{}).text) && !window.__dev.lightCmds.length);
    $('perLight').checked = true; $('perLight').dispatchEvent(new Event('change')); $('upload').click(); await sleep(500);
    rowOf(1).querySelector('.ltest').click(); await sleep(500);
    ok('test sends the mapped pin + pixels', window.__dev.lightCmds[0] === 'L2 4 1 FFFFFF');
    await sleep(2300);
    ok('test turns the light back off', window.__dev.lightCmds[1] === 'L2 4 1 000000');
    // add/remove outputs
    $('addOut').click(); const lastOut = cfg.room.outputs[cfg.room.outputs.length - 1];
    ok('new output has no pin and blocks sending', roomErrors().outs[lastOut.id] && !!lastOut);
    document.querySelector('#outList .orow:last-child .orm').click();
    ok('output removed', !cfg.room.outputs.includes(lastOut) && !Object.keys(roomErrors().outs).length);
    // align: tip the model on its side, then recover the floor from three floor points
    const tip = p => [p[0], p[2], -p[1]]; const fp = [[-1, 0, -1], [1, 0, -1], [0, 0, 1]].map(tip);
    xform(tip); ok('model tipped over', Math.abs(M.c[1]) < 1 && M.pos.some((v, i) => i % 3 === 1 && v > 3.5));
    ok('floor recovery works', applyFloor(fp));
    let miny = 1e9, maxy = -1e9; for (let i = 1; i < M.pos.length; i += 3) { miny = Math.min(miny, M.pos[i]); maxy = Math.max(maxy, M.pos[i]); }
    ok('floor at 0, ceiling about 2.7 m up', Math.abs(miny) < .05 && Math.abs(maxy - 2.7) < .06);
    ok('lights followed the model', cfg.room.lights.every(l => l.y > -.1 && l.y < 2.8));
    setMode('size'); picks.push([-3.5, 0, -4.5], [3.5, 0, -4.5]); askSize(); $('scaleLen').value = '14'; $('unitPick').value = 'ft'; $('scaleOk').click(); await sleep(300);
    let minx = 1e9, maxx = -1e9; for (let i = 0; i < M.pos.length; i += 3) { minx = Math.min(minx, M.pos[i]); maxx = Math.max(maxx, M.pos[i]); }
    ok('size set: 7 m wall becomes 14 ft', Math.abs((maxx - minx) - 14 * .3048) < .08);
    ok('alignment changes mark the layout unsaved', $('saveBar').classList.contains('show'));
    $('download').click(); await sleep(500);
    ok('revert restores the sent mapping', cfg.room.lights.length === 3);
    window.__dev.unplug(); await sleep(300);
    ok('unplug is noticed', $('connLabel').textContent!=='Connected');
    await sleep(6000);
    ok('reconnects by itself', $('connLabel').textContent==='Connected');
  }catch(e){R.push('ERROR '+e.message);}
  document.body.insertAdjacentHTML('beforeend','<pre id="RESULT">'+R.join('\n')+'</pre>');
})();
