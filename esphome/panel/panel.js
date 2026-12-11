// Air purifier control page, served by the ESPHome device itself (web_server js_include).
// Same layout as the Arduino build's MQTT control-panel.html, but it talks to the device's
// own event stream (/events) and REST endpoints instead of an MQTT broker.
//
// Open it from the device: http://air-purifier.local/
// The device refuses commands (HTTP 403) from pages loaded from anywhere else, so a copy of
// this page opened as a file can show state but not control anything.
(() => {
  const BASE = (window.WINIX_BASE || "").replace(/\/$/, "");

  // Entity names from air-purifier.yaml
  const E = {
    fan: "fan/Air Purifier",
    plasma: "switch/Plasmawave",
    oem: "switch/OEM WiFi module",
    link: "binary_sensor/Purifier link",
    refresh: "button/Refresh state",
    raw: "text/Raw attribute",
    mode: "text_sensor/Mode",
    speed: "text_sensor/Fan Speed",
    speedNum: "sensor/Fan Speed", // standalone (no external component) build: 1-3, turbo 4, sleep 0
    aq: "text_sensor/AQI Indicator",
    error: "text_sensor/Error code (E01)",
    aqi: "sensor/AQI",
    light: "sensor/Light Intensity",
    fage: "sensor/Filter Age",
    flife: "sensor/Filter Lifetime",
    frem: "sensor/Filter remaining",
    a05: "sensor/Air quality level (A05)",
  };
  const SPEED_CODE = { Low: "01", Medium: "02", High: "03", Turbo: "05", Sleep: "06" };
  const SPEED_NAME = { 1: "Low", 2: "Medium", 3: "High", 4: "Turbo" };

  const css = `
  :root {
    --bg: #f4f5f7; --card: #ffffff; --text: #1c1e21; --muted: #6b7280; --line: #e3e5e8;
    --accent: #2563eb; --accent-text: #ffffff; --ok: #16a34a; --bad: #dc2626; --warn: #d97706;
    --btn: #eef0f3; --btn-hover: #e2e5ea; --mono: ui-monospace, SFMono-Regular, Menlo, monospace;
  }
  @media (prefers-color-scheme: dark) {
    :root {
      --bg: #111316; --card: #1a1d21; --text: #e8eaed; --muted: #9aa0a6; --line: #2a2e34;
      --accent: #3b82f6; --btn: #24282e; --btn-hover: #2e333a;
    }
  }
  * { box-sizing: border-box; }
  body { margin: 0; background: var(--bg); color: var(--text);
         font: 15px/1.4 -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif; }
  esp-app { display: none; }
  main { max-width: 760px; margin: 0 auto; padding: 20px 16px 40px; }
  header { display: flex; align-items: center; justify-content: space-between; gap: 12px; margin-bottom: 16px; flex-wrap: wrap; }
  h1 { font-size: 20px; margin: 0; }
  .pill { font-size: 12px; padding: 4px 10px; border-radius: 999px; background: var(--btn); color: var(--muted); white-space: nowrap; }
  .pill.ok { background: color-mix(in srgb, var(--ok) 18%, transparent); color: var(--ok); }
  .pill.bad { background: color-mix(in srgb, var(--bad) 18%, transparent); color: var(--bad); }
  .card { background: var(--card); border: 1px solid var(--line); border-radius: 12px; padding: 16px; margin-bottom: 14px; }
  .card h2 { font-size: 13px; text-transform: uppercase; letter-spacing: .04em; color: var(--muted); margin: 0 0 12px; }
  .stats { display: grid; grid-template-columns: repeat(auto-fit, minmax(120px, 1fr)); gap: 10px; }
  .stat { background: var(--bg); border-radius: 8px; padding: 10px 12px; }
  .stat .k { font-size: 12px; color: var(--muted); }
  .stat .v { font-size: 20px; font-weight: 600; margin-top: 2px; }
  .row { display: flex; flex-wrap: wrap; gap: 8px; }
  button { font: inherit; border: 1px solid var(--line); background: var(--btn); color: var(--text);
           padding: 10px 16px; border-radius: 8px; cursor: pointer; min-width: 84px; }
  button:hover { background: var(--btn-hover); }
  button.on { background: var(--accent); border-color: var(--accent); color: var(--accent-text); }
  button.warn { border-color: var(--warn); color: var(--warn); }
  input[type=text] { flex: 1; min-width: 0; font: 14px var(--mono); padding: 10px 12px; border-radius: 8px;
                     border: 1px solid var(--line); background: var(--bg); color: var(--text); }
  pre { font: 12px/1.5 var(--mono); background: var(--bg); border-radius: 8px; padding: 10px 12px; margin: 0;
        max-height: 260px; overflow: auto; white-space: pre-wrap; word-break: break-all; }
  .raw { font: 12px var(--mono); color: var(--muted); margin-top: 10px; word-break: break-all; }
  .note { font-size: 12px; color: var(--muted); margin-top: 8px; }
  [hidden] { display: none !important; }
  `;

  const html = `
  <main>
    <header>
      <h1>Air Purifier</h1>
      <div class="row">
        <span id="device" class="pill">device: connecting…</span>
        <span id="link" class="pill">purifier: unknown</span>
      </div>
    </header>

    <section class="card">
      <h2>State</h2>
      <div class="stats">
        <div class="stat"><div class="k">Power</div><div class="v" id="s-power">–</div></div>
        <div class="stat"><div class="k">Mode</div><div class="v" id="s-mode">–</div></div>
        <div class="stat"><div class="k">Fan</div><div class="v" id="s-fan">–</div></div>
        <div class="stat"><div class="k">PlasmaWave</div><div class="v" id="s-plasma">–</div></div>
        <div class="stat"><div class="k">Air quality</div><div class="v" id="s-aq">–</div></div>
        <div class="stat"><div class="k">AQI (S08)</div><div class="v" id="s-aqi">–</div></div>
        <div class="stat"><div class="k">Light (S14)</div><div class="v" id="s-light">–</div></div>
        <div class="stat"><div class="k">Filter age</div><div class="v" id="s-fage">–</div></div>
        <div class="stat"><div class="k">Filter remaining</div><div class="v" id="s-frem">–</div></div>
        <div class="stat"><div class="k">Last update</div><div class="v" id="s-time" style="font-size:15px">–</div></div>
      </div>
      <div class="raw" id="s-raw">waiting for the device…</div>
    </section>

    <section class="card">
      <h2>Power</h2>
      <div class="row">
        <button id="b-power-on">On</button>
        <button id="b-power-off">Off</button>
        <button id="b-refresh">Refresh state</button>
      </div>
    </section>

    <section class="card">
      <h2>Fan</h2>
      <div class="row">
        <button data-attrs='{"A03":"01"}' id="b-auto">Auto</button>
        <button data-attrs='{"A04":"01"}' id="b-01">Low</button>
        <button data-attrs='{"A04":"02"}' id="b-02">Medium</button>
        <button data-attrs='{"A04":"03"}' id="b-03">High</button>
        <button data-attrs='{"A04":"05"}' id="b-05">Turbo</button>
        <button data-attrs='{"A04":"06"}' id="b-06">Sleep</button>
      </div>
    </section>

    <section class="card">
      <h2>PlasmaWave</h2>
      <div class="row">
        <button id="b-plasma-on">On</button>
        <button id="b-plasma-off">Off</button>
      </div>
    </section>

    <section class="card">
      <h2>Raw attribute</h2>
      <div class="row">
        <input type="text" id="raw" value='{"A04":"03"}' spellcheck="false">
        <button id="b-raw">Send</button>
      </div>
      <div class="note">Sent as <code>*ICT*AWS_RECV:A211 &lt;len&gt; &lt;json&gt;</code> to the purifier MCU.</div>
    </section>

    <section class="card" id="oem-card" hidden>
      <h2>OEM WiFi module</h2>
      <div class="row">
        <button id="b-oem-off">Off (ESP32 controls)</button>
        <button id="b-oem-on" class="warn">On (original app)</button>
      </div>
      <div class="note">While the original module is on, the ESP32 only listens and these buttons won't change anything.</div>
    </section>

    <section class="card">
      <h2>Traffic</h2>
      <pre id="log"></pre>
    </section>
  </main>`;

  const style = document.createElement("style");
  style.textContent = css;
  document.head.appendChild(style);
  if (!document.querySelector("meta[name=viewport]")) {
    const vp = document.createElement("meta");
    vp.name = "viewport"; vp.content = "width=device-width, initial-scale=1";
    document.head.appendChild(vp);
  }
  document.title = "Purifier Control";
  const root = document.createElement("div");
  root.innerHTML = html;
  document.body.prepend(root);

  const $ = id => document.getElementById(id);
  const logEl = $("log");
  function log(line) {
    const t = new Date().toLocaleTimeString();
    logEl.textContent = `${t}  ${line}\n` + logEl.textContent.slice(0, 20000);
  }
  function pill(id, text, ok) {
    $(id).textContent = text;
    $(id).className = "pill " + (ok ? "ok" : "bad");
  }
  function setOn(id, on) { const b = $(id); if (b) b.classList.toggle("on", !!on); }

  // ---- commands ----
  function post(entity, action, params) {
    const [domain, ...name] = entity.split("/");
    let url = `${BASE}/${domain}/${encodeURIComponent(name.join("/"))}/${action}`;
    if (params) url += "?" + new URLSearchParams(params).toString();
    // Empty body on purpose: the device's web server rejects a POST without Content-Length (HTTP 411).
    return fetch(url, { method: "POST", body: "" })
      .then(r => { if (!r.ok) log(`${action} ${entity}: HTTP ${r.status}`); })
      .catch(e => log(`${action} ${entity}: ${e.message}`));
  }
  const sendAttrs = json => { log("sent " + json); return post(E.raw, "set", { value: json }); };

  $("b-power-on").onclick = () => post(E.fan, "turn_on");
  $("b-power-off").onclick = () => post(E.fan, "turn_off");
  $("b-refresh").onclick = () => post(E.refresh, "press");
  $("b-plasma-on").onclick = () => post(E.plasma, "turn_on");
  $("b-plasma-off").onclick = () => post(E.plasma, "turn_off");
  $("b-oem-on").onclick = () => post(E.oem, "turn_on");
  $("b-oem-off").onclick = () => post(E.oem, "turn_off");
  document.querySelectorAll("button[data-attrs]").forEach(b => (b.onclick = () => sendAttrs(b.dataset.attrs)));
  $("b-raw").onclick = () => {
    const v = $("raw").value.trim();
    try { JSON.parse(v); } catch { log("raw: not valid JSON"); return; }
    sendAttrs(v);
  };

  // ---- state ----
  const S = {};  // entity id -> last state event
  const num = id => (S[id] && typeof S[id].value === "number" && !Number.isNaN(S[id].value) ? S[id].value : null);
  const txt = id => (S[id] && S[id].state != null && S[id].state !== "" ? String(S[id].state) : null);
  const isOn = id => (S[id] ? S[id].state === "ON" || S[id].value === true : null);
  const show = v => (v == null ? "–" : String(v));

  function render() {
    const on = isOn(E.fan), mode = txt(E.mode), plasma = isOn(E.plasma);
    const auto = mode === "Auto", aq = txt(E.aq);
    // 0 is both "sleep" and "nothing reported", so only call it Sleep while running in manual.
    const n = num(E.speedNum);
    const speed = txt(E.speed) || (n == null ? null : SPEED_NAME[n] || (n === 0 && on && mode === "Manual" ? "Sleep" : null));
    $("s-power").textContent = on == null ? "–" : on ? "On" : "Off";
    $("s-mode").textContent = show(mode);
    $("s-fan").textContent = show(speed);
    $("s-plasma").textContent = plasma == null ? "–" : plasma ? "On" : "Off";
    $("s-aq").textContent = show(aq);
    $("s-aq").style.color = { Good: "var(--accent)", Fair: "var(--warn)", Poor: "var(--bad)" }[aq] || "";
    $("s-aqi").textContent = show(num(E.aqi));
    $("s-light").textContent = show(num(E.light));
    $("s-fage").textContent = num(E.fage) != null ? num(E.fage) + " h" : "–";
    $("s-frem").textContent = num(E.frem) != null ? num(E.frem) + " %" : "–";

    setOn("b-power-on", on === true); setOn("b-power-off", on === false);
    setOn("b-auto", on && auto);
    for (const [name, code] of Object.entries(SPEED_CODE)) setOn("b-" + code, on && !auto && speed === name);
    setOn("b-plasma-on", plasma === true); setOn("b-plasma-off", plasma === false);

    if (S[E.oem]) {
      $("oem-card").hidden = false;
      setOn("b-oem-on", isOn(E.oem)); setOn("b-oem-off", !isOn(E.oem));
    }
    if (S[E.link]) pill("link", "purifier: " + (isOn(E.link) ? "online" : "offline"), isOn(E.link));

    // The same attribute codes the purifier reports, rebuilt from the entities.
    const two = n => (n == null ? undefined : String(n).padStart(2, "0"));
    const raw = {
      P01: num(E.flife) != null ? String(num(E.flife)) : undefined,
      A02: on == null ? undefined : on ? "1" : "0",
      A03: mode == null ? undefined : auto ? "01" : "02",
      A04: speed == null ? undefined : SPEED_CODE[speed] || speed,
      A05: two(num(E.a05)),
      A07: plasma == null ? undefined : plasma ? "1" : "0",
      A21: num(E.fage) != null ? String(num(E.fage)) : undefined,
      S07: aq == null ? undefined : { Good: "01", Fair: "02", Poor: "03" }[aq],
      S08: num(E.aqi) != null ? String(num(E.aqi)) : undefined,
      S14: num(E.light) != null ? String(num(E.light)) : undefined,
      E01: txt(E.error) || undefined,
      aq_text: aq || undefined,
      filter_remaining: num(E.frem) != null ? String(num(E.frem)) : undefined,
    };
    $("s-raw").textContent = JSON.stringify(raw);
  }

  function connect() {
    const es = new EventSource(BASE + "/events");
    es.onopen = () => pill("device", "device: connected", true);
    es.onerror = () => pill("device", "device: disconnected", false);
    es.addEventListener("state", ev => {
      let d; try { d = JSON.parse(ev.data); } catch { return; }
      if (!d.id) return;
      S[d.id] = d;
      if (d.id !== E.raw) $("s-time").textContent = new Date().toLocaleTimeString();
      render();
    });
    es.addEventListener("log", ev => {
      const line = String(ev.data).replace(/\x1b\[[0-9;]*m/g, "");
      const m = line.match(/\[winix[^\]]*\]:\s*(.*)$/);
      if (m) log(m[1].replace(/^-> MCU:/, "to MCU  ").replace(/^<- MCU:/, "MCU     "));
    });
  }
  connect();
})();
