// The page half of the web build. The guest runs on a worker (PROXY_TO_PTHREAD); this file, on the
// main thread, only moves bytes through shared memory: pad state in, finished frames and sound out.
// Layouts of the three structs are in render/web/src/window.cpp and audio/src/web_sink.cpp.
//
// The page sets window.DCWEB = { config, disc, extraArgs, onReady } before loading this file.
(function () {
  'use strict';
  const cfg = window.DCWEB || {};
  const screen = document.getElementById('screen');
  const ctx2d = screen.getContext('2d');
  let input = 0, frame = 0, audio = 0, lastSeq = -1, image = null;

  // PadControl order: A B X Y Start Up Down Left Right LT RT StickUp StickDown StickLeft StickRight.
  const KEYS = {
    KeyZ: 0, KeyX: 1, KeyA: 2, KeyS: 3, Enter: 4,
    ArrowUp: 5, ArrowDown: 6, ArrowLeft: 7, ArrowRight: 8, KeyQ: 9, KeyW: 10,
  };
  // Launcher keys, by Control bit: Screenshot 11, Capture 12, ToggleFps 13.
  const CONTROL_KEYS = { F10: 13 };
  const keys = new Float32Array(15);
  let controlBits = 0;

  addEventListener('keydown', (e) => {
    if (e.code in KEYS) { keys[KEYS[e.code]] = 1; e.preventDefault(); }
    if (e.code in CONTROL_KEYS) { controlBits |= 1 << CONTROL_KEYS[e.code]; e.preventDefault(); }
    startAudio();
  }, true);
  addEventListener('keyup', (e) => {
    if (e.code in KEYS) keys[KEYS[e.code]] = 0;
    if (e.code in CONTROL_KEYS) controlBits &= ~(1 << CONTROL_KEYS[e.code]);
  }, true);
  addEventListener('pointerdown', () => startAudio(), true);

  // Standard gamepad mapping onto the Dreamcast pad: south A, east B, west X, north Y.
  const PAD_BUTTONS = [[0, 0], [1, 1], [2, 2], [3, 3], [9, 4], [12, 5], [13, 6], [14, 7], [15, 8]];
  function pollInput() {
    const v = new Float32Array(keys);
    for (const gp of navigator.getGamepads ? navigator.getGamepads() : []) {
      if (!gp) continue;
      for (const [b, c] of PAD_BUTTONS) if (gp.buttons[b] && gp.buttons[b].pressed) v[c] = 1;
      if (gp.buttons[6]) v[9] = Math.max(v[9], gp.buttons[6].value);
      if (gp.buttons[7]) v[10] = Math.max(v[10], gp.buttons[7].value);
      const dead = 0.2, ax = gp.axes[0] || 0, ay = gp.axes[1] || 0;
      const scale = (a) => Math.min(1, (a - dead) / (1 - dead));
      if (ax < -dead) v[13] = Math.max(v[13], scale(-ax));
      if (ax > dead) v[14] = Math.max(v[14], scale(ax));
      if (ay < -dead) v[11] = Math.max(v[11], scale(-ay));
      if (ay > dead) v[12] = Math.max(v[12], scale(ay));
    }
    Module.HEAPF32.set(v, input >> 2);
    Module.HEAPU32[(input >> 2) + 15] = controlBits;
  }

  function present() {
    const u32 = Module.HEAPU32, base = frame >> 2;
    const seq = Atomics.load(u32, base);
    if (seq === lastSeq) return;
    lastSeq = seq;
    const w = u32[base + 1], h = u32[base + 2], px = u32[base + 3];
    if (!w || !h || !px) return;
    if (!image || image.width !== w || image.height !== h) {
      screen.width = w;
      screen.height = h;
      image = new ImageData(w, h);
    }
    // ImageData cannot wrap shared memory, so the frame is copied once.
    image.data.set(Module.HEAPU8.subarray(px, px + w * h * 4));
    ctx2d.putImageData(image, 0, 0);
  }

  function tick() {
    if (input) { pollInput(); present(); }
    requestAnimationFrame(tick);
  }

  // --- sound: an AudioWorklet drains the ring the guest fills -------------------------------
  let audioCtx = null;
  const WORKLET = `
class DcwebRing extends AudioWorkletProcessor {
  constructor(o) {
    super();
    const { buffer, ring } = o.processorOptions;
    this.u32 = new Uint32Array(buffer, ring, 4);
    this.frames = this.u32[0];
    this.data = new Int16Array(buffer, ring + 16, this.frames * 2);
  }
  process(_, outputs) {
    const out = outputs[0], l = out[0], r = out[1] || out[0];
    let read = Atomics.load(this.u32, 3);
    const write = Atomics.load(this.u32, 2);
    for (let i = 0; i < l.length; i++) {
      if (read === write) { l[i] = r[i] = 0; continue; }
      const at = (read & (this.frames - 1)) * 2;
      l[i] = this.data[at] / 32768;
      r[i] = this.data[at + 1] / 32768;
      read = (read + 1) >>> 0;
    }
    Atomics.store(this.u32, 3, read);
    return true;
  }
}
registerProcessor('dcweb-ring', DcwebRing);`;
  async function startAudio() {
    if (audioCtx || !audio) { if (audioCtx && audioCtx.state === 'suspended') audioCtx.resume(); return; }
    const rate = Module.HEAPU32[(audio >> 2) + 1] || 44100;
    audioCtx = new AudioContext({ sampleRate: rate });
    const url = URL.createObjectURL(new Blob([WORKLET], { type: 'text/javascript' }));
    await audioCtx.audioWorklet.addModule(url);
    const node = new AudioWorkletNode(audioCtx, 'dcweb-ring', {
      outputChannelCount: [2],
      processorOptions: { buffer: Module.HEAPU8.buffer, ring: audio },
    });
    node.connect(audioCtx.destination);
    // Whatever queued while the page waited for a gesture is stale; start from now.
    Atomics.store(Module.HEAPU32, (audio >> 2) + 3, Atomics.load(Module.HEAPU32, (audio >> 2) + 2));
  }

  const args = ['--config', cfg.config, '--window', '--vmu', '/vmu.bin']
    .concat(cfg.bios ? ['--bios', '/bios/dc_boot.bin'] : [], cfg.extraArgs || []);
  window.Module = {
    arguments: args,
    canvas: document.getElementById('canvas'),
    preRun: [() => {
      // The hub passes the disc as ?disc=/api/disc/<id>; a standalone build serves disc/game.chd.
      const disc = new URLSearchParams(location.search).get('disc') || cfg.disc;
      Module.ENV.DCWEB_DISC_URL = new URL(disc, location.href).href;
    }],
    onRuntimeInitialized() {
      input = Module._dcweb_input();
      frame = Module._dcweb_frame();
      audio = Module._dcweb_audio();
      if (typeof cfg.onReady === 'function') cfg.onReady();
    },
    print: (t) => console.log(t),
    printErr: (t) => console.warn(t),
  };
  requestAnimationFrame(tick);
})();
