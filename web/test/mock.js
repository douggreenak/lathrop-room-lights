// Simulated ESP32 following firmware/src/main.cpp's serial protocol
window.__dev = { cfg: null, clock: null, mode: 'w', day: '', log: [], lightCmds: [] };
const D = window.__dev;
function parseHM(s){const m=/^(\d+):(\d+)$/.exec(s||'');if(!m)return null;const h=+m[1],mi=+m[2];return h<24&&mi<60?h*60+mi:null;}
function respond(line){
  D.log.push(line); line=line.trim();
  if(line==='PING') return 'PONG';
  if(line==='GET') return 'CFG '+(D.cfg?JSON.stringify(D.cfg):'{}');
  if(line.startsWith('SET ')){
    let j; try{j=JSON.parse(line.slice(4));}catch{return 'ERR invalid json';}
    for(const [d,rows] of Object.entries(j.days||{})) for(const r of rows){
      const s=parseHM(r[1]),e=parseHM(r[2]); if(s===null||e===null||e<=s) return 'ERR bad period in '+d+': '+r[0];}
    D.cfg=j; return 'OK';
  }
  if(line.startsWith('TIME ')){const t=+line.slice(5); if(t<1700000000) return 'ERR bad time'; D.clock=t; return 'OK';}
  if(line.startsWith('THEME ')){const v=line.slice(6).trim(); if(v!=='light'&&v!=='dark') return 'ERR usage: THEME light|dark'; D.theme=v; return 'OK';}
  if(line.startsWith('MODE ')){D.mode=line[5]; return 'OK';}
  if(line.startsWith('DAY ')){D.day=line.slice(4)==='auto'?'':line.slice(4); return 'OK';}
  if(line.startsWith('LIGHT ')){
    const [,id,hex]=line.split(' ');
    if(!D.cfg||!D.cfg.room||!D.cfg.room.perLight) return 'ERR per-light output is off';
    if(!/^[0-9A-Fa-f]{6}$/.test(hex||'')) return 'ERR bad color';
    const l=(D.cfg.room.lights||[]).find(x=>x.id===id); const o=l&&(D.cfg.room.outputs||[]).find(x=>x.id===l.out);
    if(!l||!o) return 'ERR unknown light (is it mapped to an output and sent to the controller?)';
    D.lightCmds.push('L'+o.data+' '+l.start+' '+l.count+' '+hex.toUpperCase()); return 'OK';
  }
  if(line==='STATUS'){
    const st={fw:2,timeValid:D.clock!==null,rtc:false,mode:D.mode,letter:D.mode,bleAddr:'aa:bb:cc:dd:ee:ff',theme:D.theme||'',ap:'LathropLights',bleName:'LathropLights',channel:1,stations:1,uptime:3725,reset:D.reset||'power on',boots:5,brownouts:D.reset==='brownout'?2:0,crashes:0};
    if(D.clock!==null){st.epoch=Math.floor(Date.now()/1000)+(D.skew||0); st.epochMs=Date.now()+(D.skew||0)*1000; st.now='2026-11-25 09:05:00'; st.day=D.day||'MonFri'; st.dayOverride=!!D.day; st.period='P2'; st.minsLeft=40;}
    return 'STATUS '+JSON.stringify(st);
  }
  return 'ERR unknown command';
}
if(location.hash.includes('demo')){D.cfg={tz:'AKST9AKDT,M3.2.0,M11.1.0',mode:'w',week:['','MonFri','Tuesday','Wednesday','Thursday','MonFri',''],
 days:{MonFri:[['P1','08:00','08:50'],['P2','08:55','09:45'],['P3','09:50','10:40'],['P4','10:45','11:35']],Tuesday:[['P1','08:00','08:50']],Wednesday:[],Thursday:[],Short:[['P1','08:00','08:30']]}};D.clock=1790000000;}
let ctrl, buf='';
const enc=new TextEncoder();
const mkPort=()=>{
  const p={
    getInfo:()=>({usbVendorId:0x10C4}),
    open: async()=>{
      p.readable=new ReadableStream({start(c){ctrl=c;}});
      p.writable=new WritableStream({write(chunk){
        buf+=new TextDecoder().decode(chunk); let i;
        while((i=buf.indexOf('\n'))>=0){const l=buf.slice(0,i);buf=buf.slice(i+1);
          setTimeout(()=>{try{ctrl.enqueue(enc.encode(respond(l)+'\n'));}catch{}},5);}
      }});
    },
    close: async()=>{},
  };
  return p;
};
const thePort=mkPort(); let granted=location.hash.includes('demo');
D.unplug=()=>ctrl.close();
Object.defineProperty(navigator,'serial',{configurable:true,value:{ getPorts: async()=>granted?[thePort]:[], addEventListener(){}, requestPort: async()=>{granted=true; return thePort;} }});
