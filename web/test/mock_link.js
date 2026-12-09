// Simulated links for the Android app: a WebSocket to the controller (Wi-Fi) and the app's Bluetooth bridge.
// Both answer with mock.js's respond(). Used by run.sh's second pass (page served over http, like the app).
(() => {
  const D = window.__dev;
  D.wsUp = true; D.socks = []; D.via = []; D.bleReady = false; D.bleMute = false; D.resets = 0;
  class FakeWS {
    constructor() {
      this.readyState = 0; D.socks.push(this);
      setTimeout(() => { if (D.wsUp) { this.readyState = 1; this.onopen && this.onopen(); } else { this.readyState = 3; this.onclose && this.onclose(); } }, 20);
    }
    send(t) {
      if (this.readyState !== 1) throw new Error('closed');
      D.via.push('ws:' + t.split(' ')[0]);
      setTimeout(() => { if (this.readyState === 1 && this.onmessage) this.onmessage({ data: respond(t) }); }, 5);
    }
    close() { if (this.readyState === 3) return; this.readyState = 3; setTimeout(() => this.onclose && this.onclose(), 0); }
  }
  window.WebSocket = FakeWS;
  D.killWs = () => { D.wsUp = false; D.socks.forEach(s => s.close()); };
  window.AndroidApp = {
    save() {}, exitKiosk() {},
    bleReady: () => D.bleReady,
    bleSend(t) {
      if (!D.bleReady) return false;
      D.via.push('ble:' + t.split(' ')[0]);
      if (!D.bleMute) setTimeout(() => window.bleEvent('rx', respond(t) + '\n'), 15);
      return true;
    },
    bleReset() { D.resets++; },
    bleAddress(a) { D.addr = a; },
    linkState(up) { D.linkUp = up; },
    setPhoneTime(ms) { if (D.notOwner) return 'Only the kiosk-mode app can set this phone’s clock.'; D.phoneSet = ms; return ''; },
    phoneAutoTime() { D.autoTime = true; },
  };
  D.bleOn = () => { D.bleReady = true; window.bleEvent('state', 'Bluetooth link ready.', true); };
  D.bleOff = () => { D.bleReady = false; window.bleEvent('state', 'Bluetooth link lost.', false); };
})();
