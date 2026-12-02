// Mellivora OS browser edition - v86 harness.
//
// Same-origin, no network calls, no telemetry, no accounts. The machine is
// ephemeral by default; the optional "keep changes" checkbox persists the disk
// in the browser's own storage (IndexedDB) and never touches a server.
//
// The kernel and firmware are the real ones. The v86 emulator is loaded from
// a locally served, pinned build (see README.md for the pin and provenance).

import { V86 } from "./vendor/v86/libv86.mjs";

const ASSETS = {
  wasm: "./vendor/v86/v86.wasm",
  bios: "./vendor/bios/seabios.bin",
  vga_bios: "./vendor/bios/vgabios.bin",
  disk: "./mellivora.img",
};

const STATUS = {
  stopped: "Stopped. Press Start to boot the machine.",
  loading: "Loading emulator and firmware…",
  running: "Running.",
  unsupported:
    "This browser's emulated CPU lacks the Pentium 4 features the kernel requires (fxsr+sse+sse2). " +
    "The kernel refused to boot rather than run on hardware it does not support.",
  failed: "Boot failed. See the serial console above.",
};

const BOOT_MARKER = "MELLIVORA_BOOT_OK";
const CPU_FAIL_RE = /CPU EXCEPTION|CPU_UNSUPPORTED|CPU unsupported|Unsupported CPU|double fault|triple fault/i;

const el = (id) => document.getElementById(id);

const statusEl = el("status");
const textScreenEl = el("text-screen");
const canvasEl = el("canvas");
const captureEl = el("keyboard-capture");
const startBtn = el("start");
const resetBtn = el("reset");
const fullscreenBtn = el("fullscreen");
const downloadBtn = el("download");
const persistBox = el("persist");

let emulator = null;
let serialText = "";
let captured = false;
let diskDirty = false;

function setStatus(text, kind = "") {
  statusEl.textContent = text;
  statusEl.className = "status" + (kind ? " " + kind : "");
}

function appendSerial(byte) {
  const ch = String.fromCharCode(byte);
  serialText = (serialText + ch).slice(-65536);
  textScreenEl.textContent = serialText;
  textScreenEl.scrollTop = textScreenEl.scrollHeight;
}

function bootFailed(serial) {
  if (serial.includes(BOOT_MARKER)) return false;
  return CPU_FAIL_RE.test(serial);
}

async function fetchBuffer(url) {
  const resp = await fetch(url);
  if (!resp.ok) throw new Error(`${url}: ${resp.status}`);
  return resp.arrayBuffer();
}

function buildConfig(diskBuffer) {
  return {
    wasm_path: ASSETS.wasm,
    bios: { buffer: null },
    vga_bios: { buffer: null },
    hda: diskBuffer ? { buffer: diskBuffer } : undefined,
    memory_size: 128 * 1024 * 1024,
    vga_memory_size: 8 * 1024 * 1024,
    autostart: false,
  };
}

async function readPersistedDisk() {
  if (!persistBox.checked || !("indexedDB" in window)) return null;
  return await new Promise((resolve) => {
    const req = indexedDB.open("mellivora-browser", 1);
    req.onupgradeneeded = () => req.result.createObjectStore("disk");
    req.onsuccess = () => {
      const db = req.result;
      const tx = db.transaction("disk", "readonly");
      const get = tx.objectStore("disk").get("img");
      get.onsuccess = () => resolve(get.result || null);
      get.onerror = () => resolve(null);
    };
    req.onerror = () => resolve(null);
  });
}

async function writePersistedDisk(buffer) {
  if (!persistBox.checked || !("indexedDB" in window)) return;
  await new Promise((resolve) => {
    const req = indexedDB.open("mellivora-browser", 1);
    req.onupgradeneeded = () => req.result.createObjectStore("disk");
    req.onsuccess = () => {
      const db = req.result;
      const tx = db.transaction("disk", "readwrite");
      tx.objectStore("disk").put(buffer, "img");
      tx.oncomplete = () => resolve();
      tx.onerror = () => resolve();
    };
    req.onerror = () => resolve();
  });
}

async function start() {
  if (emulator) return;
  startBtn.disabled = true;
  setStatus(STATUS.loading);
  try {
    const [disk, bios, vgaBios] = await Promise.all([
      fetchBuffer(ASSETS.disk).catch(() => null),
      fetchBuffer(ASSETS.bios),
      fetchBuffer(ASSETS.vga_bios),
    ]);
    const persisted = await readPersistedDisk();
    const cfg = buildConfig(persisted || disk);
    cfg.bios.buffer = bios;
    cfg.vga_bios.buffer = vgaBios;
    serialText = "";
    textScreenEl.textContent = "";

    emulator = new V86(cfg);
    emulator.add_listener("serial0-output-byte", (b) => {
      appendSerial(b);
      diskDirty = true;
      if (serialText.includes(BOOT_MARKER)) {
        setStatus(STATUS.running, "ok");
      } else if (bootFailed(serialText)) {
        setStatus(STATUS.unsupported, "err");
      }
    });
    emulator.add_listener("emulator-ready", () => {
      setStatus(STATUS.running, "ok");
      emulator.run();
      enableRunningControls(true);
    });
  } catch (err) {
    setStatus(STATUS.failed + ` (${err.message})`, "err");
    startBtn.disabled = false;
  }
}

function enableRunningControls(on) {
  resetBtn.disabled = !on;
  downloadBtn.disabled = !on;
}

function reset() {
  if (!emulator) return;
  const wasRunning = true;
  emulator.stop();
  emulator.destroy();
  emulator = null;
  serialText = "";
  textScreenEl.textContent = "";
  setStatus(STATUS.loading);
  diskDirty = false;
  startBtn.disabled = false;
  enableRunningControls(false);
  start();
}

function download() {
  if (!emulator) return;
  try {
    const buffer = emulator.automatically_download();
    if (buffer) {
      const blob = new Blob([buffer]);
      const url = URL.createObjectURL(blob);
      const a = document.createElement("a");
      a.href = url;
      a.download = "mellivora-browser.img";
      a.click();
      setTimeout(() => URL.revokeObjectURL(url), 5000);
    }
  } catch (err) {
    setStatus(`Download failed: ${err.message}`, "err");
  }
}

function toggleFullscreen() {
  const wrap = el("screen-wrap");
  if (!document.fullscreenElement) {
    wrap.requestFullscreen?.();
  } else {
    document.exitFullscreen?.();
  }
}

function setCaptured(on) {
  captured = on;
  captureEl.hidden = on;
  if (emulator) emulator.keyboard_set_status(on);
}

captureEl.addEventListener("click", () => setCaptured(true));
window.addEventListener("keydown", (e) => {
  if (e.key === "Escape" && captured) setCaptured(false);
  if (emulator && captured) emulator.keyboard_send_scancodes?.();
});

startBtn.addEventListener("click", start);
resetBtn.addEventListener("click", reset);
fullscreenBtn.addEventListener("click", toggleFullscreen);
downloadBtn.addEventListener("click", download);
persistBox.addEventListener("change", async () => {
  if (!persistBox.checked) return;
  // Flush the current disk so a later reload restores it.
  if (emulator) {
    try {
      const buf = emulator.automatically_download();
      if (buf) await writePersistedDisk(buf);
    } catch (_) {
      /* no-op */
    }
  }
});

window.addEventListener("beforeunload", async () => {
  if (emulator && diskDirty) {
    try {
      const buf = emulator.automatically_download();
      if (buf && persistBox.checked) await writePersistedDisk(buf);
    } catch (_) {
      /* no-op */
    }
  }
});

setStatus(STATUS.stopped);
