// eQ-3 MAX! (ESPHome) – Seite in der Seitenleiste
// Ohne Build-Werkzeuge: einfaches Web Component, spricht per Websocket mit der Integration.

const TYPE_NAMES = {
  0x00: "PairPing", 0x01: "PairPong", 0x02: "Ack", 0x03: "TimeInformation",
  0x10: "ConfigWeekProfile", 0x11: "ConfigTemperatures", 0x12: "ConfigValve",
  0x20: "AddLinkPartner", 0x21: "RemoveLinkPartner", 0x22: "SetGroupId", 0x23: "RemoveGroupId",
  0x30: "ShutterContactState", 0x40: "SetTemperature", 0x42: "WallThermostatControl",
  0x43: "SetComfortTemperature", 0x44: "SetEcoTemperature", 0x50: "PushButtonState",
  0x60: "ThermostatState", 0x70: "WallThermostatState", 0x82: "SetDisplayActualTemp",
  0xF0: "Reset", 0xF1: "WakeUp",
};
const MODES = ["Auto", "Manuell", "Temporär", "Boost"];

function esc(s) {
  return String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
}
function fmtNum(v, digits = 1, unit = "") {
  return v === null || v === undefined ? "–" : `${Number(v).toFixed(digits).replace(".", ",")}${unit}`;
}
function ago(ts) {
  if (!ts) return "noch nie";
  const s = Math.round(Date.now() / 1000 - ts);
  if (s < 60) return `vor ${s} s`;
  if (s < 3600) return `vor ${Math.round(s / 60)} min`;
  if (s < 86400) return `vor ${Math.round(s / 3600)} h`;
  return `vor ${Math.round(s / 86400)} Tagen`;
}

class EsphomeMaxPanel extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({ mode: "open" });
    this._data = null;
    this._error = null;
    this._busy = {};
    this._pick = {}; // gewählte, noch nicht bestätigte Sensoren (überlebt das Neuzeichnen alle 5 s)
  }

  set hass(hass) {
    const first = !this._hass;
    this._hass = hass;
    if (first) this._refresh();
    else this._renderHeaderOnly();
  }
  set narrow(v) { this._narrow = v; }
  set panel(p) { this._panel = p; }

  connectedCallback() {
    this._timer = setInterval(() => this._refresh(), 5000);
  }
  disconnectedCallback() {
    clearInterval(this._timer);
  }

  _entryId() {
    return this._panel?.config?.entry_id;
  }

  async _ws(type, extra = {}) {
    return this._hass.callWS({ type, entry_id: this._entryId(), ...extra });
  }

  async _refresh() {
    if (!this._hass) return;
    try {
      this._data = await this._ws("esphome_max/state");
      this._error = null;
    } catch (e) {
      this._error = e.message || String(e);
    }
    // Nicht neu zeichnen, solange jemand gerade in einem Feld arbeitet
    const active = this.shadowRoot.activeElement;
    if (active && ["INPUT", "SELECT"].includes(active.tagName)) return;
    this._render();
  }

  _renderHeaderOnly() {
    const el = this.shadowRoot.getElementById("airtime");
    if (el && this._data) el.innerHTML = this._airtimeHtml();
  }

  _airtimeHtml() {
    const d = this._data;
    const st = d.airtime_entity ? this._hass.states[d.airtime_entity] : null;
    const brake = d.brake_entity ? this._hass.states[d.brake_entity] : null;
    if (!st) return "Sendezeit: –";
    const v = parseFloat(st.state);
    const pct = Math.min(100, (v / 36) * 100);
    const col = pct > 85 ? "var(--error-color)" : pct > 60 ? "var(--warning-color)" : "var(--success-color)";
    return `Sendezeit letzte Stunde: <b>${fmtNum(v, 1, " s")}</b> von 36 s
      <div class="bar"><div style="width:${pct}%;background:${col}"></div></div>
      ${brake ? `Sendezeitbremse: <b>${brake.state === "on" ? "an" : "AUS"}</b>` : ""}`;
  }

  _sensorOptions(selected, kind, exclude = [], emptyLabel = "– keiner –") {
    const states = Object.values(this._hass.states);
    const list = states.filter((s) => {
      const dc = s.attributes.device_class;
      if (kind === "temperature") return s.entity_id.startsWith("sensor.") && dc === "temperature";
      return s.entity_id.startsWith("binary_sensor.") && ["window", "door", "opening"].includes(dc) && !exclude.includes(s.entity_id);
    });
    list.sort((a, b) => (a.attributes.friendly_name || a.entity_id).localeCompare(b.attributes.friendly_name || b.entity_id));
    let html = `<option value="">${esc(emptyLabel)}</option>`;
    for (const s of list) {
      const name = s.attributes.friendly_name || s.entity_id;
      const val = kind === "temperature" ? ` (${s.state} °C)` : ` (${s.state === "on" ? "offen" : s.state === "off" ? "zu" : s.state})`;
      html += `<option value="${esc(s.entity_id)}" ${s.entity_id === selected ? "selected" : ""}>${esc(name)}${esc(val)}</option>`;
    }
    return html;
  }

  _areaOptions(selected) {
    const areas = Object.values(this._hass.areas || {}).sort((a, b) => a.name.localeCompare(b.name));
    let html = `<option value="">– kein Bereich –</option>`;
    for (const a of areas) html += `<option value="${esc(a.area_id)}" ${a.area_id === selected ? "selected" : ""}>${esc(a.name)}</option>`;
    return html;
  }

  _deviceCard(dev) {
    const st = [];
    if (dev.is_radiator || dev.is_wall) {
      st.push(`Modus <b>${dev.mode === null ? "–" : MODES[dev.mode]}</b>`);
      st.push(`Soll <b>${fmtNum(dev.target, 1, " °C")}</b>`);
      st.push(`Raum <b>${fmtNum(dev.room_temperature, 1, " °C")}</b>`);
      if (dev.measured !== null && dev.vwt?.linked) st.push(`am Gerät ${fmtNum(dev.measured, 1, " °C")}`);
    }
    if (dev.is_radiator) st.push(`Ventil <b>${fmtNum(dev.valve, 0, " %")}</b>`);
    if (dev.window_open !== null) st.push(`Fenster <b>${dev.window_open ? "offen" : "zu"}</b>`);
    if (dev.battery_low) st.push(`<span class="warn">Batterie schwach</span>`);
    st.push(`Empfang ${fmtNum(dev.rssi, 0, " dBm")}`);
    st.push(`zuletzt ${ago(dev.last_seen)}`);

    let virt = "";
    if (dev.is_radiator) {
      const vwt = dev.vwt;
      const vwc = dev.vwc;
      const contacts = vwc?.entity_ids || [];
      const nameOf = (eid) => this._hass.states[eid]?.attributes.friendly_name || eid;
      const status = (v) => v.linked
        ? `<span class="ok">\u2714\uFE0E verknüpft</span>`
        : `<span class="warn">wartet auf Bestätigung vom Thermostat …</span>`;

      const row = (title, detail, btn) => `
        <div class="linkrow">
          <div class="linkinfo"><div>${title}</div><div class="muted small eid" title="${detail}">${detail}</div></div>
          ${btn}
        </div>`;
      const num = (v) => (isNaN(Number(v)) ? esc(v) : fmtNum(v, 1, " °C"));

      // Raumtemperatur (virtuelles Wandthermostat)
      let vwtHtml;
      if (vwt) {
        const t = this._hass.states[vwt.entity_id];
        vwtHtml = `<div class="small">${status(vwt)} · virtuelles Wandthermostat ${esc(vwt.address)}</div>` +
          row(`<b>${esc(nameOf(vwt.entity_id))}</b>${t ? ` · ${num(t.state)}` : ""}`, esc(vwt.entity_id),
            `<button class="danger small-btn" data-act="vwt-unlink" data-addr="${dev.address}">Trennen</button>`);
      } else {
        vwtHtml = `
          <div class="muted small">nicht verknüpft – das Thermostat regelt nach seinem eigenen Fühler</div>
          <div class="pick">
            <select id="vwt-${dev.address}" data-pick="vwt-${dev.address}">${this._sensorOptions(this._pick[`vwt-${dev.address}`], "temperature", [], "Sensor wählen …")}</select>
            <button class="small-btn" data-act="vwt-link" data-addr="${dev.address}">Verknüpfen</button>
          </div>`;
      }

      // Fensterkontakte (ein virtueller Kontakt für alle Fenster)
      let vwcHtml = "";
      if (vwc) {
        vwcHtml += `<div class="small">${status(vwc)} · virtueller Fensterkontakt ${esc(vwc.address)}${contacts.length > 1 ? " · offen, sobald ein Fenster offen ist" : ""}</div>`;
        vwcHtml += contacts.map((eid) => {
          const st = this._hass.states[eid];
          const open = st?.state === "on";
          const stTxt = open ? `<span class="warn">offen</span>` : st?.state === "off" ? "zu" : esc(st?.state || "?");
          return row(`<b>${esc(nameOf(eid))}</b> · ${stTxt}`, esc(eid),
            `<button class="danger small-btn" data-act="vwc-del" data-addr="${dev.address}" data-entity="${esc(eid)}">Trennen</button>`);
        }).join("");
      } else {
        vwcHtml += `<div class="muted small">nicht verknüpft</div>`;
      }
      vwcHtml += `
        <div class="pick">
          <select id="vwc-${dev.address}" data-pick="vwc-${dev.address}">${this._sensorOptions(this._pick[`vwc-${dev.address}`], "contact", contacts, contacts.length ? "weiteres Fenster wählen …" : "Kontakt wählen …")}</select>
          <button class="small-btn" data-act="vwc-add" data-addr="${dev.address}">${contacts.length ? "Hinzufügen" : "Verknüpfen"}</button>
        </div>
        ${contacts.length > 1 ? `<div class="right"><button class="danger small-btn" data-act="vwc-clear" data-addr="${dev.address}">Alle Fenster trennen</button></div>` : ""}`;

      virt = `
        <div class="section"><div class="label">Raumtemperatur</div><div class="body">${vwtHtml}</div></div>
        <div class="section"><div class="label">Fensterkontakte</div><div class="body">${vwcHtml}</div></div>`;
    }

    const busy = this._busy[dev.address] ? `<span class="muted">${esc(this._busy[dev.address])}</span>` : "";
    return `
      <ha-card>
        <div class="card">
          <div class="title">
            <input class="name" data-act="name" data-dev="${esc(dev.device_id || "")}" value="${esc(dev.name)}">
            <select data-act="area" data-dev="${esc(dev.device_id || "")}">${this._areaOptions(dev.area_id)}</select>
          </div>
          <div class="muted">${esc(dev.type_name)} · Adresse ${esc(dev.address)}${dev.serial ? ` · ${esc(dev.serial)}` : ""}</div>
          <div class="status">${st.join(" · ")}</div>
          ${virt}
          <div class="buttons">
            ${dev.climate_entity ? `<button data-act="more" data-entity="${esc(dev.climate_entity)}">Bedienen</button>` : ""}
            ${dev.is_radiator || dev.is_wall ? `<button data-act="cmd" data-cmd="status" data-addr="${dev.address}">Status abfragen</button>` : ""}
            ${dev.is_radiator ? `<button data-act="cmd" data-cmd="send_settings" data-addr="${dev.address}">Einstellungen senden</button>` : ""}
            ${dev.device_id ? `<a href="/config/devices/device/${esc(dev.device_id)}"><button>Gerät öffnen</button></a>` : ""}
            <button class="danger" data-act="forget" data-addr="${dev.address}">Entfernen</button>
            ${busy}
          </div>
        </div>
      </ha-card>`;
  }

  _render() {
    const root = this.shadowRoot;
    if (this._error && !this._data) {
      root.innerHTML = `<style>${this._css()}</style><div class="page"><ha-card><div class="card">Fehler: ${esc(this._error)}</div></ha-card></div>`;
      return;
    }
    if (!this._data) {
      root.innerHTML = `<style>${this._css()}</style><div class="page">Lade …</div>`;
      return;
    }
    const d = this._data;
    const areas = this._hass.areas || {};
    const groups = {};
    for (const dev of d.devices) {
      const name = dev.area_id && areas[dev.area_id] ? areas[dev.area_id].name : "Ohne Bereich";
      (groups[name] ||= []).push(dev);
    }
    const groupNames = Object.keys(groups).sort((a, b) => (a === "Ohne Bereich") - (b === "Ohne Bereich") || a.localeCompare(b));

    const pairing = d.pairing_remaining > 0
      ? `<span class="ok">Anlernmodus aktiv – noch ${d.pairing_remaining} s. Jetzt am Gerät Boost länger als 3 s halten.</span>`
      : `<button data-act="pair">Anlernen (60 s)</button>`;

    const log = d.log.map((m) => {
      const t = new Date(m.time * 1000).toLocaleTimeString("de-DE");
      return `<tr><td>${t}</td><td>${m.src} → ${m.dst}</td><td>${esc(TYPE_NAMES[m.type] || m.type)}</td><td class="mono col-data">${esc(m.payload)}</td><td>${fmtNum(m.rssi, 0)}</td></tr>`;
    }).join("");

    root.innerHTML = `
      <style>${this._css()}</style>
      <div class="toolbar"><ha-menu-button></ha-menu-button><div class="main-title">MAX! Heizung</div></div>
      <div class="page">
        <ha-card>
          <div class="card">
            <div class="title"><b>Funkbrücke</b> <span class="muted">${esc(d.prefix)} · Zentrale ${esc(d.bridge_address || "–")}</span></div>
            <div id="airtime">${this._airtimeHtml()}</div>
            <div class="buttons">${pairing}</div>
            ${this._error ? `<div class="warn">${esc(this._error)}</div>` : ""}
          </div>
        </ha-card>
        ${d.devices.length === 0 ? `<ha-card><div class="card">Noch keine Geräte. „Anlernen“ drücken und am Thermostat Boost länger als 3 s halten (vorher ggf. auf Werkseinstellung zurücksetzen).</div></ha-card>` : ""}
        ${groupNames.map((g) => `<h2>${esc(g)}</h2><div class="grid">${groups[g].map((dev) => this._deviceCard(dev)).join("")}</div>`).join("")}
        <h2>Letzte Telegramme</h2>
        <ha-card><div class="card"><div class="tablewrap"><table><thead><tr><th>Zeit</th><th>Von → An</th><th>Typ</th><th class="col-data">Daten</th><th>dBm</th></tr></thead><tbody>${log || `<tr><td colspan="5">–</td></tr>`}</tbody></table></div></div></ha-card>
      </div>`;

    const menu = root.querySelector("ha-menu-button");
    if (menu) { menu.hass = this._hass; menu.narrow = this._narrow; }
    root.querySelectorAll("select[data-pick]").forEach((el) => {
      el.addEventListener("change", () => { this._pick[el.dataset.pick] = el.value; });
    });
    root.querySelectorAll("[data-act]").forEach((el) => {
      const ev = el.tagName === "SELECT" || el.tagName === "INPUT" ? "change" : "click";
      el.addEventListener(ev, (e) => this._onAction(e, el));
    });
  }

  async _onAction(e, el) {
    const act = el.dataset.act;
    const addr = el.dataset.addr;
    const setBusy = (text) => { if (addr) { this._busy[addr] = text; } };
    try {
      if (act === "pair") {
        await this._ws("esphome_max/pair", { seconds: 60 });
      } else if (act === "vwt-link") {
        const sel = this.shadowRoot.getElementById(`vwt-${addr}`);
        if (!sel?.value) { this._error = "Bitte zuerst einen Temperatursensor wählen."; this._render(); return; }
        this._error = null;
        setBusy("wird verknüpft …");
        await this._ws("esphome_max/set_vwt", { address: addr, entity_id: sel.value });
        delete this._pick[`vwt-${addr}`];
      } else if (act === "vwt-unlink") {
        if (!confirm("Raumtemperatur-Verknüpfung trennen? Das Thermostat regelt danach wieder nach seinem eigenen Fühler.")) return;
        setBusy("Verknüpfung wird gelöst …");
        await this._ws("esphome_max/set_vwt", { address: addr, entity_id: null });
      } else if (act === "vwc-add" || act === "vwc-del" || act === "vwc-clear") {
        const dev = this._data.devices.find((d) => d.address === addr);
        let list = [...(dev?.vwc?.entity_ids || [])];
        if (act === "vwc-add") {
          const sel = this.shadowRoot.getElementById(`vwc-${addr}`);
          if (!sel?.value) { this._error = "Bitte zuerst einen Fensterkontakt wählen."; this._render(); return; }
          this._error = null;
          list.push(sel.value);
        } else if (act === "vwc-clear") {
          if (!confirm("Alle Fensterkontakte trennen? Die Verknüpfung am Thermostat wird gelöst.")) return;
          list = [];
        } else {
          list = list.filter((x) => x !== el.dataset.entity);
          if (!list.length && !confirm("Letzten Fensterkontakt trennen? Die Verknüpfung am Thermostat wird gelöst.")) return;
        }
        setBusy(list.length ? "wird übernommen …" : "Verknüpfung wird gelöst …");
        await this._ws("esphome_max/set_vwc", { address: addr, entity_ids: list });
        delete this._pick[`vwc-${addr}`];
      } else if (act === "cmd") {
        setBusy("gesendet …");
        await this._ws("esphome_max/command", { address: addr, command: el.dataset.cmd });
      } else if (act === "forget") {
        if (!confirm(`Gerät ${addr} aus der Integration entfernen? Am Gerät selbst ändert sich nichts.`)) return;
        await this._ws("esphome_max/forget", { address: addr });
      } else if (act === "name" && el.dataset.dev) {
        await this._hass.callWS({ type: "config/device_registry/update", device_id: el.dataset.dev, name_by_user: el.value || null });
      } else if (act === "area" && el.dataset.dev) {
        await this._hass.callWS({ type: "config/device_registry/update", device_id: el.dataset.dev, area_id: el.value || null });
      } else if (act === "more") {
        this.dispatchEvent(new CustomEvent("hass-more-info", { bubbles: true, composed: true, detail: { entityId: el.dataset.entity } }));
        return;
      }
    } catch (err) {
      this._error = err.message || String(err);
    }
    el.blur();
    setTimeout(() => { if (addr) delete this._busy[addr]; }, 4000);
    this._refresh();
  }

  _css() {
    return `
      .section { display:flex; gap:12px; padding:10px 0; border-top:1px solid var(--divider-color); align-items:flex-start; }
      .section .label { width:130px; flex-shrink:0; color: var(--secondary-text-color); padding-top:2px; }
      .section .body { flex:1; min-width:0; display:flex; flex-direction:column; gap:8px; }
      .linkrow { display:flex; align-items:center; gap:10px; padding:6px 10px; border-radius:8px; background: var(--secondary-background-color); }
      .linkinfo { flex:1; min-width:0; overflow-wrap:anywhere; }
      .pick { display:flex; gap:8px; align-items:center; }
      .pick select { flex:1; min-width:0; width:100%; }
      .linkinfo .eid { white-space:nowrap; overflow:hidden; text-overflow:ellipsis; margin:0; }
      .linkinfo b { font-weight:600; }
      .tablewrap { overflow-x:auto; }
      td, th { white-space:nowrap; }
      .right { display:flex; justify-content:flex-end; }
      button.small-btn { padding:4px 12px; flex-shrink:0; }
      @media (max-width: 600px) {
        .section { flex-direction:column; gap:6px; align-items:stretch; }
        .section .label { width:auto; font-weight:500; color: var(--primary-text-color); }
        .page { padding: 8px; }
        .card { padding: 12px; }
        h2 { margin: 16px 4px 8px; }
        .linkrow { padding:6px 8px; gap:8px; }
        table { font-size: 0.8em; }
        th, td { padding: 4px 6px; }
        .col-data { display:none; }
      }
      .chips { display:flex; flex-wrap:wrap; gap:6px; align-items:center; flex:1; }
      .chip { display:inline-flex; align-items:center; gap:4px; padding:2px 4px 2px 10px; border-radius:14px; background: var(--secondary-background-color); font-size:13px; }
      .chip.open { background: rgba(255,152,0,.25); }
      .chip .x { border:none; background:none; color: var(--secondary-text-color); cursor:pointer; font-size:16px; padding:0 6px; }
      .small { font-size:12px; margin:-4px 0 6px; }
      :host { display:block; background: var(--primary-background-color); min-height:100vh; color: var(--primary-text-color); }
      .toolbar { display:flex; align-items:center; height:56px; padding:0 12px; background: var(--app-header-background-color, var(--primary-color)); color: var(--app-header-text-color, white); font-size:20px; }
      .main-title { margin-left: 8px; }
      .page { padding: 16px; max-width: 1400px; margin: 0 auto; }
      h2 { font-weight: 400; margin: 24px 4px 8px; }
      .grid { display:grid; grid-template-columns: repeat(auto-fill, minmax(min(380px, 100%), 1fr)); gap: 12px; }
      ha-card { display:block; margin-bottom: 12px; }
      .card { padding: 16px; }
      .title { display:flex; gap:8px; align-items:center; flex-wrap:wrap; margin-bottom:4px; }
      .name { font-size: 18px; flex: 1; min-width: 160px; }
      input, select { font: inherit; padding: 6px 8px; border-radius: 6px; border: 1px solid var(--divider-color); background: var(--card-background-color); color: var(--primary-text-color); }
      .row { display:flex; gap:8px; align-items:center; flex-wrap:wrap; margin-top:8px; }
      .row label { width: 150px; color: var(--secondary-text-color); }
      .row select { flex:1; min-width: 180px; }
      .status { margin: 8px 0; line-height: 1.6; }
      .muted { color: var(--secondary-text-color); font-size: 0.9em; }
      .ok { color: var(--success-color); }
      .warn { color: var(--warning-color); }
      .buttons { display:flex; gap:8px; flex-wrap:wrap; margin-top: 12px; align-items:center; }
      button { font: inherit; cursor:pointer; padding: 6px 12px; border-radius: 6px; border: 1px solid var(--primary-color); background: transparent; color: var(--primary-color); }
      button:hover { background: var(--secondary-background-color); }
      button.danger { border-color: var(--error-color); color: var(--error-color); }
      .bar { height: 8px; background: var(--divider-color); border-radius: 4px; overflow:hidden; margin: 6px 0 10px; max-width: 400px; }
      .bar > div { height: 100%; }
      table { width:100%; border-collapse: collapse; font-size: 0.9em; }
      th, td { text-align:left; padding: 4px 8px; border-bottom: 1px solid var(--divider-color); }
      .mono { font-family: monospace; }
    `;
  }
}

customElements.define("esphome-max-panel", EsphomeMaxPanel);
