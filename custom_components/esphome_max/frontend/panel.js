// eQ-3 MAX! (ESPHome) – Seite in der Seitenleiste
// Ohne Build-Werkzeuge: einfaches Web Component, spricht per Websocket mit der Integration.
// Wochenprogramm-Darstellung angelehnt an die Karte von eq3_max (ma-schmitz/eq3_max, MIT).

const PANEL_VERSION = "0.6.2";  // muss zur Version in manifest.json passen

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
// Anzeige Montag zuerst; gespeichert wird mit deutschen Tagesnamen (wie eq3_max)
const WEEKDAYS = ["Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"];
const DAY_SHORT = { Montag: "Mo", Dienstag: "Di", Mittwoch: "Mi", Donnerstag: "Do", Freitag: "Fr", Samstag: "Sa", Sonntag: "So" };
const FACTORY_WEEKEND = [{ temperature: 17, until: "06:00" }, { temperature: 21, until: "22:00" }, { temperature: 17, until: "24:00" }];
const FACTORY_WEEKDAY = [
  { temperature: 17, until: "06:00" }, { temperature: 21, until: "09:00" }, { temperature: 17, until: "17:00" },
  { temperature: 21, until: "23:00" }, { temperature: 17, until: "24:00" },
];
const TABS = [
  { id: "overview", icon: "mdi:thermometer", title: "Übersicht" },
  { id: "links", icon: "mdi:link-variant", title: "Verknüpfungen" },
  { id: "week", icon: "mdi:calendar-clock", title: "Wochenprogramm" },
];

function esc(s) {
  return String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
}
function fmtNum(v, digits = 1, unit = "") {
  return v === null || v === undefined || v === "" || isNaN(Number(v)) ? "–" : `${Number(v).toFixed(digits).replace(".", ",")}${unit}`;
}
function ago(ts) {
  if (!ts) return "noch nie";
  const s = Math.round(Date.now() / 1000 - ts);
  if (s < 60) return `vor ${s} s`;
  if (s < 3600) return `vor ${Math.round(s / 60)} min`;
  if (s < 86400) return `vor ${Math.round(s / 3600)} h`;
  return `vor ${Math.round(s / 86400)} Tagen`;
}
function minutes(hhmm) {
  const [hh, mm] = String(hhmm).split(":").map(Number);
  return hh * 60 + mm;
}
function hhmm(min) {
  return `${String(Math.floor(min / 60)).padStart(2, "0")}:${String(min % 60).padStart(2, "0")}`;
}
// Farbe einer Temperatur: über den Farbton verlaufend (kalt blau → 18 °C türkis → 19 °C bernstein → 21 °C orange
// → warm rot), damit Zwischenwerte kräftig bleiben statt grau zu werden
const TEMP_HUES = [[15, 215], [17, 202], [18, 170], [19, 42], [21, 22], [24, 4]];
function tempColor(t) {
  const v = Math.max(TEMP_HUES[0][0], Math.min(TEMP_HUES[TEMP_HUES.length - 1][0], Number(t)));
  let hue = TEMP_HUES[0][1];
  for (let i = 1; i < TEMP_HUES.length; i++) {
    const [t0, h0] = TEMP_HUES[i - 1];
    const [t1, h1] = TEMP_HUES[i];
    if (v <= t1) { hue = h0 + (h1 - h0) * ((v - t0) / (t1 - t0)); break; }
  }
  return `hsl(${Math.round(hue)}, 66%, 54%)`;
}
// Beschriftung im Balken: ganze Grade ab 1,25 h, halbe (z. B. 22,5) ab 2,5 h
function barLabel(temp, len) {
  const half = temp % 1 !== 0;
  return len >= (half ? 150 : 75) ? fmtNum(temp, half ? 1 : 0) : "";
}
function profileDay(points) {
  let from = "00:00";
  return (points || []).map((p) => {
    const to = p.until || "24:00";
    const seg = { from, to, temperature: Number(p.temperature) };
    from = to;
    return seg;
  });
}
function sameDay(a, b) {
  const norm = (pts) => JSON.stringify((pts || []).map((p, k, arr) => [Number(p.temperature), k === arr.length - 1 ? "24:00" : (p.until || "24:00")]));
  return norm(a) === norm(b);
}
// Programm als Gruppen gleicher Tage (spart Aufrufe)
function weekGroups(profile) {
  const groups = {};
  for (const d of WEEKDAYS) {
    const pts = profile?.[d];
    if (!pts?.length) continue;
    const clean = pts.map((p, k, a) => (k === a.length - 1 ? { temperature: Number(p.temperature) } : { temperature: Number(p.temperature), until: p.until }));
    (groups[JSON.stringify(clean)] ||= []).push(d);
  }
  return groups;
}
function profileErrors(segs) {
  const errs = [];
  const ends = segs.slice(0, -1).map((s) => minutes(s.to));
  if (ends.some((v, i) => (i > 0 && v <= ends[i - 1]) || v <= 0 || v >= 1440)) errs.push("Die Endzeiten müssen von oben nach unten steigen.");
  if (ends.some((v) => isNaN(v) || v % 5)) errs.push("Endzeiten nur in 5-Minuten-Schritten.");
  return errs;
}

// Bestehendes DOM an neues HTML angleichen, statt es zu ersetzen. So bleiben Scrollposition,
// Fokus, geöffnete Auswahllisten und gezeichnete HA-Elemente erhalten (kein Springen beim Aktualisieren).
function morph(from, to) {
  if (from.nodeType !== to.nodeType || from.nodeName !== to.nodeName) {
    from.replaceWith(to.cloneNode(true));
    return;
  }
  if (from.nodeType === Node.TEXT_NODE || from.nodeType === Node.COMMENT_NODE) {
    if (from.nodeValue !== to.nodeValue) from.nodeValue = to.nodeValue;
    return;
  }
  if (from.nodeType !== Node.ELEMENT_NODE) return;
  for (const a of Array.from(from.attributes)) if (!to.hasAttribute(a.name)) from.removeAttribute(a.name);
  for (const a of Array.from(to.attributes)) if (from.getAttribute(a.name) !== a.value) from.setAttribute(a.name, a.value);
  const focused = from.getRootNode().activeElement === from;
  const fc = Array.from(from.childNodes);
  const tc = Array.from(to.childNodes);
  for (let i = 0; i < tc.length; i++) {
    if (i < fc.length) morph(fc[i], tc[i]);
    else from.appendChild(tc[i].cloneNode(true));
  }
  for (let i = tc.length; i < fc.length; i++) fc[i].remove();
  if (!focused) {
    if (from.tagName === "INPUT" && from.value !== (to.getAttribute("value") ?? "")) from.value = to.getAttribute("value") ?? "";
    if (from.tagName === "SELECT") {
      const sel = to.querySelector("option[selected]");
      const v = sel ? sel.value : (to.options[0]?.value ?? "");
      if (from.value !== v) from.value = v;
    }
  }
}

class EsphomeMaxPanel extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({ mode: "open" });
    this._data = null;
    this._error = null;
    this._busy = {};
    this._pick = {};   // gewählte, noch nicht bestätigte Sensoren (überlebt das Neuzeichnen)
    this._tab = {};    // offener Tab je Gerät
    this._week = {};   // offener Tages-Editor je Gerät
    this._msg = {};    // Hinweis je Gerät
    // Ereignisse zentral abfangen (die Elemente bleiben beim Aktualisieren bestehen)
    this.shadowRoot.addEventListener("click", (e) => {
      const el = e.target.closest("[data-act]");
      if (!el || el.tagName === "SELECT" || el.tagName === "INPUT") return;
      this._onAction(e, el);
    });
    this.shadowRoot.addEventListener("change", (e) => {
      const el = e.target;
      if (el.dataset?.pick) this._pick[el.dataset.pick] = el.value;
      if (el.dataset?.act && (el.tagName === "SELECT" || el.tagName === "INPUT")) this._onAction(e, el);
    });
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
    this._onKey = (ev) => { if (ev.key === "Escape" && Object.keys(this._week).length) { this._week = {}; this._render(); } };
    document.addEventListener("keydown", this._onKey);
  }
  disconnectedCallback() { clearInterval(this._timer); document.removeEventListener("keydown", this._onKey); }

  _entryId() { return this._panel?.config?.entry_id; }
  async _ws(type, extra = {}) { return this._hass.callWS({ type, entry_id: this._entryId(), ...extra }); }

  async _refresh() {
    if (!this._hass) return;
    try {
      this._data = await this._ws("esphome_max/state");
      this._error = null;
    } catch (e) {
      this._error = e.message || String(e);
    }
    const active = this.shadowRoot.activeElement;
    if (active && ["INPUT", "SELECT"].includes(active.tagName)) return;  // nicht beim Tippen/Auswählen neu zeichnen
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
    if (!st) return `<div class="muted">Sendezeit: –</div>`;
    const v = parseFloat(st.state);
    const pct = Math.min(100, (v / 36) * 100);
    const col = pct > 85 ? "var(--error-color)" : pct > 60 ? "var(--warning-color)" : "var(--success-color)";
    return `<div class="airtime"><span>Sendezeit letzte Stunde</span><b>${fmtNum(v, 1, " s")} <span class="muted">von 36 s</span></b></div>
      <div class="meter"><div style="width:${pct}%;background:${col}"></div></div>
      ${brake ? `<div class="muted small">Sendezeitbremse: <b class="${brake.state === "on" ? "" : "warn"}">${brake.state === "on" ? "an" : "aus"}</b></div>` : ""}`;
  }

  _sensorOptions(selected, kind, exclude = [], emptyLabel = "– keiner –") {
    const list = Object.values(this._hass.states).filter((s) => {
      const dc = s.attributes.device_class;
      if (kind === "temperature") return s.entity_id.startsWith("sensor.") && dc === "temperature";
      return s.entity_id.startsWith("binary_sensor.") && ["window", "door", "opening"].includes(dc) && !exclude.includes(s.entity_id);
    });
    list.sort((a, b) => (a.attributes.friendly_name || a.entity_id).localeCompare(b.attributes.friendly_name || b.entity_id));
    let html = `<option value="">${esc(emptyLabel)}</option>`;
    for (const s of list) {
      const name = s.attributes.friendly_name || s.entity_id;
      const val = kind === "temperature" ? ` (${fmtNum(s.state, 1, " °C")})` : ` (${s.state === "on" ? "offen" : s.state === "off" ? "zu" : s.state})`;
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

  // ------------------------------------------------------------------ Gerätekarte

  _deviceCard(dev) {
    const isThermo = dev.is_radiator || dev.is_wall;
    const tabs = isThermo ? TABS : [TABS[0]];
    const tab = tabs.find((t) => t.id === this._tab[dev.address]) ? this._tab[dev.address] : "overview";
    const icon = dev.is_radiator ? "mdi:radiator" : dev.is_wall ? "mdi:thermostat" : dev.device_type === 4 ? "mdi:window-open-variant" : "mdi:remote";
    const area = dev.area_id && this._hass.areas?.[dev.area_id] ? this._hass.areas[dev.area_id].name : null;
    const heating = dev.is_radiator && dev.valve > 0;

    const head = `
      <div class="dh">
        <div class="ic ${heating ? "heat" : ""}"><ha-icon icon="${icon}"></ha-icon></div>
        <div class="t">
          <input class="name" data-act="name" data-dev="${esc(dev.device_id || "")}" value="${esc(dev.name)}" title="Name ändern">
          <div class="k">${esc([area, dev.type_name, dev.address].filter(Boolean).join(" · "))}</div>
        </div>
        ${isThermo ? `<div class="big"><div class="now">${fmtNum(dev.room_temperature, 1, "°")}</div><div class="k">Soll ${fmtNum(dev.target, 1, "°")}</div></div>` : ""}
      </div>`;
    const tabBar = tabs.length > 1 ? `
      <div class="tabs">${tabs.map((t) => `
        <button class="tab ${t.id === tab ? "on" : ""}" data-act="tab" data-tab="${t.id}" data-addr="${dev.address}">
          <ha-icon icon="${t.icon}"></ha-icon><span>${t.title}</span></button>`).join("")}
      </div>` : "";
    // Alle Tabs liegen übereinander im selben Feld; nur der offene ist sichtbar. So ist die Karte immer so hoch
    // wie der größte Tab (in der Regel die Übersicht) und springt beim Umschalten nicht.
    const render = { overview: () => this._overviewTab(dev), links: () => this._linksTab(dev), week: () => this._weekTab(dev) };
    const bodies = tabs.map((t) => `<div class="body${t.id === tab ? "" : " off"}" ${t.id === tab ? "" : 'aria-hidden="true" inert'}>${render[t.id]()}</div>`).join("");
    return `<div class="hcard"><div class="card">${head}${tabBar}<div class="stack">${bodies}</div></div></div>`;
  }

  _row(label, value, small = "") {
    return `<div class="row"><div class="l">${label}${small ? `<small>${small}</small>` : ""}</div><div class="v">${value}</div></div>`;
  }

  _overviewTab(dev) {
    const isThermo = dev.is_radiator || dev.is_wall;
    const rows = [];
    if (isThermo) {
      rows.push(this._row("Modus", `<b>${dev.mode === null ? "–" : MODES[dev.mode]}</b>`));
      rows.push(this._row("Solltemperatur", `<b>${fmtNum(dev.target, 1, " °C")}</b>`));
      const src = dev.vwt?.linked ? (this._hass.states[dev.vwt.entity_id]?.attributes.friendly_name || dev.vwt.entity_id) : "Fühler am Gerät";
      rows.push(this._row("Raumtemperatur", `<b>${fmtNum(dev.room_temperature, 1, " °C")}</b>`, esc(src)));
      if (dev.vwt?.linked && dev.measured !== null) rows.push(this._row("Temperatur am Gerät", fmtNum(dev.measured, 1, " °C")));
    }
    if (dev.is_radiator) rows.push(this._row("Ventil", `<div class="valve"><div style="width:${Math.max(0, Math.min(100, dev.valve || 0))}%"></div></div><b>${fmtNum(dev.valve, 0, " %")}</b>`));
    if (dev.window_open !== null) rows.push(this._row("Fenster", dev.window_open ? `<span class="chip warn">offen</span>` : "zu"));
    rows.push(this._row("Batterie", dev.battery_low ? `<span class="chip bad">schwach</span>` : "ok"));
    rows.push(this._row("Empfang", fmtNum(dev.rssi, 0, " dBm"), `zuletzt gehört ${ago(dev.last_seen)}`));
    rows.push(this._row("Bereich", `<select data-act="area" data-dev="${esc(dev.device_id || "")}">${this._areaOptions(dev.area_id)}</select>`));
    const busy = this._busy[dev.address] ? `<div class="note">${esc(this._busy[dev.address])}</div>` : "";
    return `${rows.join("")}${busy}
      <div class="foot">
        ${dev.climate_entity ? `<button class="btn p" data-act="more" data-entity="${esc(dev.climate_entity)}">Bedienen</button>` : ""}
        ${isThermo ? `<button class="btn" data-act="cmd" data-cmd="status" data-addr="${dev.address}">Status abfragen</button>` : ""}
        ${dev.is_radiator ? `<button class="btn" data-act="cmd" data-cmd="send_settings" data-addr="${dev.address}">Einstellungen senden</button>` : ""}
        ${dev.device_id ? `<a href="/config/devices/device/${esc(dev.device_id)}"><button class="btn">Gerät öffnen</button></a>` : ""}
        <span class="grow"></span>
        <button class="btn danger" data-act="forget" data-addr="${dev.address}">Entfernen</button>
      </div>`;
  }

  _partnerSection(dev) {
    const isWall = dev.is_wall;
    const partners = dev.partners || [];
    const byAddr = Object.fromEntries(this._data.devices.map((d) => [d.address, d]));
    const candidates = this._data.devices.filter((d) => (isWall ? d.is_radiator : d.is_wall) && !partners.some((p) => p.address === d.address));
    if (!isWall && !partners.length && !candidates.length) return "";  // kein Wandthermostat angelernt – Karte kompakt halten
    const title = isWall ? "Heizkörper" : "Wandthermostat";
    const icon = isWall ? "mdi:radiator" : "mdi:thermostat";
    const st = (p) => p.linked ? `<span class="chip ok">verknüpft</span>`
      : p.error ? `<span class="chip bad">${esc(p.error)}</span>` : `<span class="chip warn">wartet auf Bestätigung</span>`;
    let html = `<div class="sect"><h4><ha-icon icon="${icon}"></ha-icon>${title}</h4>`;
    html += partners.map((p) => {
      const o = byAddr[p.address];
      const val = o ? (isWall ? `Ventil ${fmtNum(o.valve, 0, " %")}` : `Ist ${fmtNum(o.measured, 1, " °C")}`) : "";
      return `<div class="item"><div class="info"><div><b>${esc(o?.name || p.address)}</b>${val ? ` · ${val}` : ""}</div>
        <div class="eid">${st(p)} · ${esc(p.address)}</div></div>
        <button class="btn danger sm" data-act="wall-unlink" data-addr="${dev.address}" data-partner="${esc(p.address)}">Trennen</button></div>`;
    }).join("");
    const key = `wall-${dev.address}`;
    if (candidates.length) {
      html += `<div class="pick">
          <select id="${key}" data-pick="${key}"><option value="">${isWall ? "Heizkörper wählen …" : "Wandthermostat wählen …"}</option>
            ${candidates.map((c) => `<option value="${c.address}" ${this._pick[key] === c.address ? "selected" : ""}>${esc(c.name)} (${c.address})</option>`).join("")}
          </select>
          <button class="btn sm" data-act="wall-link" data-addr="${dev.address}">Verknüpfen</button>
        </div>`;
    } else if (!partners.length) {
      html += `<div class="hint">Kein ${isWall ? "Heizkörperthermostat" : "Wandthermostat"} an dieser Funkbrücke angelernt.</div>`;
    }
    html += `<div class="hint">${isWall
      ? "Das Wandthermostat schickt Soll- und Ist-Temperatur direkt an die verknüpften Heizkörper."
      : "Das Wandthermostat übernimmt Raumtemperatur und Bedienung. Beide Geräte müssen hier angelernt sein."}</div>`;
    if (!isWall && partners.length && dev.vwt) html += `<div class="note warn">Achtung: Zusätzlich ist ein virtuelles Wandthermostat verknüpft – es sollte nur eins von beiden sein.</div>`;
    return html + `</div>`;
  }

  _linksTab(dev) {
    if (dev.is_wall) {
      return this._partnerSection(dev) + (this._busy[dev.address] ? `<div class="note">${esc(this._busy[dev.address])}</div>` : "");
    }
    const vwt = dev.vwt;
    const vwc = dev.vwc;
    const contacts = vwc?.entity_ids || [];
    const nameOf = (eid) => this._hass.states[eid]?.attributes.friendly_name || eid;
    const status = (v) => v.linked ? `<span class="chip ok">verknüpft</span>` : `<span class="chip warn">wartet auf Bestätigung</span>`;
    const item = (title, detail, btn) => `
      <div class="item"><div class="info"><div>${title}</div><div class="eid" title="${detail}">${detail}</div></div>${btn}</div>`;

    let html = `<div class="sect"><h4><ha-icon icon="mdi:thermometer"></ha-icon>Raumtemperatur ${vwt ? status(vwt) : ""}</h4>`;
    if (vwt) {
      const t = this._hass.states[vwt.entity_id];
      html += item(`<b>${esc(nameOf(vwt.entity_id))}</b> · ${fmtNum(t?.state, 1, " °C")}`, esc(vwt.entity_id),
        `<button class="btn danger sm" data-act="vwt-unlink" data-addr="${dev.address}">Trennen</button>`);
      html += `<div class="hint">Virtuelles Wandthermostat ${esc(vwt.address)} · alle 5 min und bei Änderung</div>`;
    } else {
      html += `<div class="hint">Nicht verknüpft – das Thermostat regelt nach seinem eigenen Fühler.</div>
        <div class="pick">
          <select id="vwt-${dev.address}" data-pick="vwt-${dev.address}">${this._sensorOptions(this._pick[`vwt-${dev.address}`], "temperature", [], "Temperatursensor wählen …")}</select>
          <button class="btn sm" data-act="vwt-link" data-addr="${dev.address}">Verknüpfen</button>
        </div>`;
    }

    html += `</div><div class="sect"><h4><ha-icon icon="mdi:window-open-variant"></ha-icon>Fensterkontakte ${vwc ? status(vwc) : ""}${contacts.length > 1 ? `<span class="grow"></span><button class="link danger" data-act="vwc-clear" data-addr="${dev.address}">Alle trennen</button>` : ""}</h4>`;
    html += contacts.map((eid) => {
      const st = this._hass.states[eid];
      const open = st?.state === "on";
      const stTxt = open ? `<span class="chip warn">offen</span>` : st?.state === "off" ? "zu" : esc(st?.state || "?");
      return item(`<b>${esc(nameOf(eid))}</b> · ${stTxt}`, esc(eid),
        `<button class="btn danger sm" data-act="vwc-del" data-addr="${dev.address}" data-entity="${esc(eid)}">Trennen</button>`);
    }).join("");
    html += `
      <div class="pick">
        <select id="vwc-${dev.address}" data-pick="vwc-${dev.address}">${this._sensorOptions(this._pick[`vwc-${dev.address}`], "contact", contacts, contacts.length ? "weiteres Fenster wählen …" : "Fensterkontakt wählen …")}</select>
        <button class="btn sm" data-act="vwc-add" data-addr="${dev.address}">${contacts.length ? "Hinzufügen" : "Verknüpfen"}</button>
      </div>`;
    html += `<div class="hint">${vwc
      ? `Virtueller Fensterkontakt ${esc(vwc.address)} · offen, sobald ein Fenster offen ist`
      : "Mehrere Fenster ergeben zusammen einen Kontakt."}</div>`;
    html += `</div>` + this._partnerSection(dev);
    if (this._busy[dev.address]) html += `<div class="note">${esc(this._busy[dev.address])}</div>`;
    return html;
  }

  // ------------------------------------------------------------------ Wochenprogramm

  _linkedPartners(dev) {
    return (dev.partners || []).filter((p) => p.linked).map((p) => this._data.devices.find((d) => d.address === p.address)).filter(Boolean);
  }

  _weekTab(dev) {
    const w = this._week[dev.address];
    const profile = dev.week_profile || {};
    const writing = dev.week_writing || [];
    const factory = (day) => (["Samstag", "Sonntag"].includes(day) ? FACTORY_WEEKEND : FACTORY_WEEKDAY);
    const anyKnown = WEEKDAYS.some((d) => profile[d]?.length);
    const bars = WEEKDAYS.map((day) => {
      const pts = profile[day];
      const known = Array.isArray(pts) && pts.length > 0;
      // Unbekannte Tage: blass das Werksprogramm (läuft nach dem Zurücksetzen, ist aber nicht bestätigt)
      const segs = profileDay(known ? pts : factory(day));
      const inner = segs.map((s) => {
        const len = minutes(s.to) - minutes(s.from);
        return `<span style="flex:${len};background:${tempColor(s.temperature)}" title="${s.from}–${s.to}: ${fmtNum(s.temperature, 1, " °C")}">${barLabel(s.temperature, len)}</span>`;
      }).join("");
      const cls = `bar${known ? "" : " assumed"}${w && w.day === day ? " sel" : ""}${writing.includes(day) ? " writing" : ""}`;
      return `<span class="dl">${DAY_SHORT[day]}</span>
        <button class="${cls}" data-act="week-edit" data-addr="${dev.address}" data-day="${day}" title="${day}${known ? "" : " (nicht bestätigt)"} – antippen zum Bearbeiten">${inner}</button>`;
    }).join("");
    let html = `<div class="week">${bars}<div class="axis"><span>0</span><span>6</span><span>12</span><span>18</span><span>24</span></div></div>`;
    if (!WEEKDAYS.every((d) => profile[d]?.length)) {
      html += `<div class="hint"><span class="legend"></span> blass = noch nicht geschrieben (Werksprogramm angenommen) – das Thermostat meldet sein Programm nicht</div>`;
    }
    html += `<div class="hint center">Tag antippen zum Bearbeiten · jeder Tag ≈ 1 s Sendezeit</div>`;
    // Verknüpfte Geräte im selben Raum sollten dasselbe Programm haben
    for (const p of this._linkedPartners(dev)) {
      const diff = WEEKDAYS.filter((d) => profile[d]?.length && !sameDay(profile[d], p.week_profile?.[d]));
      if (diff.length) {
        html += `<div class="note warn"><span class="grow">Programm weicht von <b>${esc(p.name)}</b> ab (${diff.map((d) => DAY_SHORT[d]).join(", ")}). Verknüpfte Geräte sollten dasselbe Programm haben.</span>
          <button class="btn sm" data-act="week-sync" data-addr="${dev.address}" data-partner="${p.address}" ${writing.length ? "disabled" : ""}>Übertragen</button></div>`;
      }
    }
    if (!w && dev.eq3_climate) {
      const eq3 = this._hass.states[dev.eq3_climate]?.attributes.wochenprogramm || {};
      const days = WEEKDAYS.filter((d) => eq3[d]?.length);
      const same = days.length && days.every((d) => JSON.stringify((eq3[d] || []).map((p) => [Number(p.temperature), p.until || "24:00"])) === JSON.stringify((profile[d] || []).map((p) => [Number(p.temperature), p.until])));
      if (days.length && !same) {
        html += `<div class="note"><span class="grow">Das Programm aus eq3_max (${days.length} Tage) für dieses Gerät ist noch vorhanden.</span>
          <button class="btn sm p" data-act="week-eq3" data-addr="${dev.address}" ${writing.length ? "disabled" : ""}>Übernehmen</button></div>`;
      }
    }
    if (writing.length) html += `<div class="note warn"><ha-icon icon="mdi:timer-sand"></ha-icon> wird geschrieben: ${writing.map((d) => DAY_SHORT[d]).join(", ")}</div>`;
    if (dev.week_error && !writing.length) html += `<div class="note bad">Letztes Schreiben abgebrochen – ${esc(dev.week_error)}</div>`;
    const m = this._msg[dev.address];
    if (m) html += `<div class="note ${m.bad ? "bad" : m.ok ? "ok" : ""}">${esc(m.text)}</div>`;
    return html;
  }

  _weekEditor(dev, w) {
    const segs = w.segments;
    segs.forEach((s, i) => { s.from = i === 0 ? "00:00" : segs[i - 1].to; });
    const timeSel = (value, i) => {
      const [hh, mm] = value.split(":");
      const hours = Array.from({ length: 24 }, (_, k) => String(k).padStart(2, "0"));
      const mins = Array.from({ length: 12 }, (_, k) => String(k * 5).padStart(2, "0"));
      if (!mins.includes(mm)) mins.push(mm);
      return `<span class="time">
        <select class="tsel" data-act="seg-h" data-addr="${dev.address}" data-i="${i}">${hours.map((h) => `<option ${h === hh ? "selected" : ""}>${h}</option>`).join("")}</select>:<select class="tsel" data-act="seg-m" data-addr="${dev.address}" data-i="${i}">${mins.map((x) => `<option ${x === mm ? "selected" : ""}>${x}</option>`).join("")}</select>
      </span>`;
    };
    const rows = segs.map((s, i) => {
      const last = i === segs.length - 1;
      return `<div class="pt">
        <span class="from">${s.from}</span><span class="dash">–</span>
        ${last ? `<span class="from">24:00</span>` : timeSel(s.to, i)}
        <span class="st">
          <button data-act="seg-t" data-dir="-1" data-addr="${dev.address}" data-i="${i}" ${s.temperature <= 4.5 ? "disabled" : ""}>−</button>
          <span style="color:${tempColor(s.temperature)}">${fmtNum(s.temperature, 1, " °C")}</span>
          <button data-act="seg-t" data-dir="1" data-addr="${dev.address}" data-i="${i}" ${s.temperature >= 30.5 ? "disabled" : ""}>+</button>
        </span>
        ${last ? `<span class="delph"></span>` : `<button class="del" title="Zeitraum entfernen" data-act="seg-del" data-addr="${dev.address}" data-i="${i}">×</button>`}
      </div>`;
    }).join("");
    const errs = profileErrors(segs);
    const sources = this._copySources(dev);
    const n = w.targets.size;
    return `<div class="backdrop" data-act="week-cancel" data-addr="${dev.address}"></div>
    <div class="dlg" role="dialog" aria-modal="true">
      <div class="grab"></div>
      <div class="dlg-h">
        <div class="ic"><ha-icon icon="mdi:calendar-clock"></ha-icon></div>
        <div class="t"><div class="n">${w.day} bearbeiten</div><div class="k">${esc(dev.name)}${w.template ? ` · <span class="chip warn">Vorlage: Werksprogramm</span>` : ""}</div></div>
        <button class="x" title="Schließen" data-act="week-cancel" data-addr="${dev.address}">×</button>
      </div>
      <div class="dlg-b">
      <div class="dayprev">${profileDay(segs.map((x, k) => ({ temperature: x.temperature, until: k === segs.length - 1 ? "24:00" : x.to }))).map((x) => {
        const len = Math.max(0, minutes(x.to) - minutes(x.from));
        return `<span style="flex:${len};background:${tempColor(x.temperature)}">${barLabel(x.temperature, len)}</span>`;
      }).join("")}</div>
      <div class="axis"><span>0</span><span>6</span><span>12</span><span>18</span><span>24</span></div>
      ${rows}
      ${segs.length < 13 ? `<button class="link" data-act="seg-add" data-addr="${dev.address}">+ Zeitraum einfügen</button>` : ""}
      <div class="days"><span>Schreiben auf:</span>
        ${WEEKDAYS.map((d) => `<button class="d ${w.targets.has(d) ? "on" : ""}" data-act="week-target" data-addr="${dev.address}" data-day="${d}">${DAY_SHORT[d]}</button>`).join("")}
        <button class="link" data-act="week-all" data-addr="${dev.address}">${n === 7 ? "keinen" : "alle"}</button>
      </div>
      ${this._linkedPartners(dev).length ? `<label class="partners"><input type="checkbox" data-act="week-partners" data-addr="${dev.address}" ${w.partners !== false ? "checked" : ""}>
        auch auf verknüpfte Geräte schreiben (${this._linkedPartners(dev).map((p) => esc(p.name)).join(", ")})</label>` : ""}
      ${errs.map((e) => `<div class="note bad">${e}</div>`).join("")}
      </div>
      <div class="dlg-f">
        ${sources.length ? `<select class="copy" data-act="week-copy" data-addr="${dev.address}"><option value="">Kopieren von …</option>${sources.map((s) => `<option value="${esc(s.key)}">${esc(s.name)}</option>`).join("")}</select>` : ""}
        <span class="grow"></span>
        <button class="btn" data-act="week-cancel" data-addr="${dev.address}">Verwerfen</button>
        <button class="btn p" data-act="week-write" data-addr="${dev.address}" ${!n || errs.length || this._busy[dev.address] ? "disabled" : ""}>${n === 1 ? "Auf 1 Tag schreiben" : `Auf ${n} Tage schreiben`}</button>
      </div>
    </div>`;
  }

  /** Woher ein Tagesprogramm kopiert werden kann: andere Tage, andere Thermostate, eq3_max. */
  _copySources(dev) {
    const out = [];
    const w = this._week[dev.address];
    for (const d of WEEKDAYS) if (d !== w.day && dev.week_profile?.[d]?.length) out.push({ key: `self|${d}`, name: `${d} (dieses Gerät)` });
    for (const o of this._data.devices) {
      if (o.address !== dev.address && o.week_profile?.[w.day]?.length) out.push({ key: `dev|${o.address}`, name: `${o.name} – ${w.day}` });
    }
    for (const st of Object.values(this._hass.states)) {
      if (st.entity_id.startsWith("climate.") && st.attributes.wochenprogramm?.[w.day]?.length) {
        out.push({ key: `eq3|${st.entity_id}`, name: `eq3_max: ${st.attributes.friendly_name || st.entity_id} – ${w.day}${st.entity_id === dev.eq3_climate ? " (gleiches Gerät)" : ""}` });
      }
    }
    return out;
  }

  _copyPoints(dev, key) {
    const w = this._week[dev.address];
    const [kind, ref] = key.split("|");
    if (kind === "self") return dev.week_profile[ref];
    if (kind === "dev") return this._data.devices.find((d) => d.address === ref)?.week_profile?.[w.day];
    if (kind === "eq3") return this._hass.states[ref]?.attributes.wochenprogramm?.[w.day];
    return null;
  }

  // ------------------------------------------------------------------ Seite

  _render() {
    const root = this.shadowRoot;
    if (this._error && !this._data) {
      root.innerHTML = `<style>${this._css()}</style><div class="page"><div class="hcard"><div class="card">Fehler: ${esc(this._error)}</div></div></div>`;  // ohne .app: nächster Aufbau komplett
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
      ? `<div class="note ok">Anlernmodus aktiv – noch ${d.pairing_remaining} s. Jetzt am Gerät Boost länger als 3 s halten.</div>`
      : `<button class="btn" data-act="pair">Anlernen (60 s)</button>`;
    const log = d.log.map((m) => {
      const t = new Date(m.time * 1000).toLocaleTimeString("de-DE");
      return `<tr><td>${t}</td><td>${m.src} → ${m.dst}</td><td>${esc(TYPE_NAMES[m.type] || m.type)}</td><td class="mono col-data">${esc(m.payload)}</td><td>${fmtNum(m.rssi, 0)}</td></tr>`;
    }).join("");

    const html = `
      <div class="toolbar"><ha-menu-button></ha-menu-button><div class="main-title">MAX! Heizung</div><span class="ver">v${PANEL_VERSION}</span></div>
      <div class="page">
        ${this._panel?.config?.version && this._panel.config.version !== PANEL_VERSION
          ? `<div class="note bad" style="margin-bottom:12px">Seite (v${PANEL_VERSION}) und laufende Integration (v${esc(this._panel.config.version)}) passen nicht zusammen. Nach einem Update bitte Home Assistant neu starten und danach die Seite neu laden.</div>`
          : ""}
        <div class="hcard"><div class="card bridge">
          <div class="dh">
            <div class="ic"><ha-icon icon="mdi:radio-tower"></ha-icon></div>
            <div class="t"><div class="n">Funkbrücke</div><div class="k">${esc(d.prefix)} · Zentrale ${esc(d.bridge_address || "–")}</div></div>
            <div>${pairing}</div>
          </div>
          <div class="body" id="airtime">${this._airtimeHtml()}</div>
          ${this._error ? `<div class="body"><div class="note bad">${esc(this._error)}</div></div>` : ""}
        </div></div>
        ${d.devices.length === 0 ? `<div class="hcard"><div class="card"><div class="body">Noch keine Geräte. „Anlernen“ drücken und am Thermostat Boost länger als 3 s halten (vorher ggf. auf Werkseinstellung zurücksetzen).</div></div></div>` : ""}
        ${groupNames.map((g) => `<h2>${esc(g)}</h2><div class="grid">${groups[g].map((dev) => this._deviceCard(dev)).join("")}</div>`).join("")}
        <h2>Letzte Telegramme</h2>
        ${(() => { const a = Object.keys(this._week)[0]; const dv = a && d.devices.find((x) => x.address === a); return dv ? `<div class="dlg-wrap">${this._weekEditor(dv, this._week[a])}</div>` : ""; })()}
        <div class="hcard"><div class="card"><div class="body tablewrap"><table><thead><tr><th>Zeit</th><th>Von → An</th><th>Typ</th><th class="col-data">Daten</th><th>dBm</th></tr></thead><tbody>${log || `<tr><td colspan="5">–</td></tr>`}</tbody></table></div></div></div>
      </div>`;
    if (html === this._lastHtml && root.querySelector(".app")) return;  // nichts geändert
    this._lastHtml = html;
    let app = root.querySelector(".app");
    if (!app) {
      root.innerHTML = `<style>${this._css()}</style><div class="app"></div>`;
      app = root.querySelector(".app");
      app.innerHTML = html;
    } else {
      const tpl = document.createElement("template");
      tpl.innerHTML = `<div class="app">${html}</div>`;
      morph(app, tpl.content.firstElementChild);
    }
    const menu = root.querySelector("ha-menu-button");
    if (menu) { menu.hass = this._hass; menu.narrow = this._narrow; }
  }

  async _onAction(e, el) {
    const act = el.dataset.act;
    const addr = el.dataset.addr;
    const dev = addr ? this._data.devices.find((x) => x.address === addr) : null;
    const w = addr ? this._week[addr] : null;
    const setBusy = (text) => { if (addr) this._busy[addr] = text; };
    const local = () => { el.blur(); this._render(); };  // nur Anzeige ändern, nichts senden

    // --- reine Bedienung der Seite
    if (act === "tab") { this._tab[addr] = el.dataset.tab; return local(); }
    if (act === "week-edit") {
      const day = el.dataset.day;
      const pts = dev.week_profile?.[day];
      const known = pts?.length > 0;
      const tpl = ["Samstag", "Sonntag"].includes(day) ? FACTORY_WEEKEND : FACTORY_WEEKDAY;
      this._week = {};
      this._week[addr] = { day, segments: profileDay(known ? pts : tpl), template: !known, targets: new Set([day]) };
      delete this._msg[addr];
      return local();
    }
    if (w) {
      const i = Number(el.dataset.i);
      const s = w.segments[i];
      if (act === "seg-t") { s.temperature = Math.max(4.5, Math.min(30.5, s.temperature + 0.5 * Number(el.dataset.dir))); return local(); }
      if (act === "seg-h" || act === "seg-m") {
        const [hh, mm] = s.to.split(":");
        s.to = act === "seg-h" ? `${el.value}:${mm}` : `${hh}:${el.value}`;
        return local();
      }
      if (act === "seg-del") { w.segments.splice(i, 1); return local(); }
      if (act === "seg-add") {
        const segs = w.segments;
        let longest = 0;
        segs.forEach((x, k) => { if (minutes(x.to) - minutes(x.from) > minutes(segs[longest].to) - minutes(segs[longest].from)) longest = k; });
        const x = segs[longest];
        const mid = Math.round((minutes(x.from) + minutes(x.to)) / 2 / 30) * 30;
        segs.splice(longest, 0, { from: x.from, to: hhmm(mid), temperature: x.temperature });
        return local();
      }
      if (act === "week-target") { const d = el.dataset.day; w.targets.has(d) ? w.targets.delete(d) : w.targets.add(d); return local(); }
      if (act === "week-all") { w.targets = w.targets.size === 7 ? new Set() : new Set(WEEKDAYS); return local(); }
      if (act === "week-cancel") { delete this._week[addr]; return local(); }
      if (act === "week-partners") { w.partners = el.checked; return; }
      if (act === "week-copy") {
        const pts = el.value ? this._copyPoints(dev, el.value) : null;
        if (pts?.length) { w.segments = profileDay(pts); w.template = false; }
        return local();
      }
    }

    // --- Aktionen mit Funk/Integration
    try {
      if (act === "pair") {
        await this._ws("esphome_max/pair", { seconds: 60 });
      } else if (act === "week-eq3") {
        const eq3 = this._hass.states[dev.eq3_climate]?.attributes.wochenprogramm || {};
        const days = WEEKDAYS.filter((d) => eq3[d]?.length);
        if (!confirm(`Wochenprogramm aus eq3_max auf ${days.length} Tage schreiben? Das sind ${days.length} Funktelegramme (ca. ${days.length} s Sendezeit).`)) return;
        const groups = {};
        for (const d of days) {
          const pts = eq3[d].map((p, k, a) => (k === a.length - 1 ? { temperature: Number(p.temperature) } : { temperature: Number(p.temperature), until: p.until }));
          (groups[JSON.stringify(pts)] ||= []).push(d);
        }
        setBusy("wird geschrieben …");
        const withP = this._linkedPartners(dev).length > 0;
        for (const [pts, ds] of Object.entries(groups)) await this._ws("esphome_max/set_week", { address: addr, days: ds, points: JSON.parse(pts), ...(withP ? { include_partners: true } : {}) });
        this._msg[addr] = { text: "Wird ans Thermostat geschickt – die Tage werden kräftig, sobald sie quittiert sind." };
      } else if (act === "week-sync") {
        const partner = this._data.devices.find((d) => d.address === el.dataset.partner);
        const groups = weekGroups(dev.week_profile);
        const n = Object.values(groups).reduce((a, ds) => a + ds.length, 0);
        if (!confirm(`Programm von ${dev.name} auf ${partner?.name || el.dataset.partner} übertragen? ${n} Funktelegramme (ca. ${n} s Sendezeit).`)) return;
        setBusy("wird übertragen …");
        for (const [pts, ds] of Object.entries(groups)) await this._ws("esphome_max/set_week", { address: el.dataset.partner, days: ds, points: JSON.parse(pts) });
        this._msg[addr] = { text: "Wird übertragen – der Hinweis verschwindet, sobald alle Tage quittiert sind." };
      } else if (act === "week-write") {
        const segs = w.segments;
        const points = segs.map((s, k) => (k === segs.length - 1 ? { temperature: s.temperature } : { temperature: s.temperature, until: s.to }));
        setBusy("wird geschrieben …");
        const withPartners = w.partners !== false && this._linkedPartners(dev).length > 0;
        // include_partners nur mitschicken, wenn gewünscht (ältere Integrationsstände kennen das Feld nicht)
        await this._ws("esphome_max/set_week", { address: addr, days: WEEKDAYS.filter((d) => w.targets.has(d)), points, ...(withPartners ? { include_partners: true } : {}) });
        delete this._week[addr];
        this._msg[addr] = { text: "Wird ans Thermostat geschickt – die Tage erscheinen, sobald sie quittiert sind." };
      } else if (act === "vwt-link") {
        const sel = this.shadowRoot.getElementById(`vwt-${addr}`);
        if (!sel?.value) { this._error = "Bitte zuerst einen Temperatursensor wählen."; return this._render(); }
        setBusy("wird verknüpft …");
        await this._ws("esphome_max/set_vwt", { address: addr, entity_id: sel.value });
        delete this._pick[`vwt-${addr}`];
      } else if (act === "vwt-unlink") {
        if (!confirm("Raumtemperatur-Verknüpfung trennen? Das Thermostat regelt danach wieder nach seinem eigenen Fühler.")) return;
        setBusy("Verknüpfung wird gelöst …");
        await this._ws("esphome_max/set_vwt", { address: addr, entity_id: null });
      } else if (act === "vwc-add" || act === "vwc-del" || act === "vwc-clear") {
        let list = [...(dev?.vwc?.entity_ids || [])];
        if (act === "vwc-add") {
          const sel = this.shadowRoot.getElementById(`vwc-${addr}`);
          if (!sel?.value) { this._error = "Bitte zuerst einen Fensterkontakt wählen."; return this._render(); }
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
      } else if (act === "wall-link") {
        const sel = this.shadowRoot.getElementById(`wall-${addr}`);
        if (!sel?.value) { this._error = "Bitte zuerst ein Gerät wählen."; return this._render(); }
        setBusy("wird verknüpft …");
        await this._ws("esphome_max/set_wall_link", { address: addr, partner: sel.value, link: true });
        delete this._pick[`wall-${addr}`];
      } else if (act === "wall-unlink") {
        if (!confirm("Verknüpfung zwischen Wandthermostat und Heizkörper trennen?")) return;
        setBusy("Verknüpfung wird gelöst …");
        await this._ws("esphome_max/set_wall_link", { address: addr, partner: el.dataset.partner, link: false });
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
      this._error = null;
    } catch (err) {
      if (addr && act === "week-write") this._msg[addr] = { text: err.message || String(err), bad: true };
      else this._error = err.message || String(err);
    }
    el.blur();
    setTimeout(() => { if (addr) delete this._busy[addr]; }, 4000);
    this._refresh();
  }

  _css() {
    return `
      :host { display:block; background: var(--primary-background-color); height:100vh; color: var(--primary-text-color);
        --mx-accent: var(--primary-color); --mx-muted: var(--secondary-text-color); --mx-div: var(--divider-color); --mx-card: var(--card-background-color, #1c1c1c);
        display:flex; flex-direction:column; }
      .app { display:flex; flex-direction:column; flex:1; min-height:0; }
      .toolbar { display:flex; align-items:center; height:56px; padding:0 12px; flex:none; background: var(--app-header-background-color, var(--primary-color)); color: var(--app-header-text-color, white); font-size:20px; }
      .main-title { margin-left: 8px; }
      .ver { margin-left: auto; font-size: 12px; opacity: .6; }
      .page { flex:1; overflow-y:auto; padding: 16px; box-sizing:border-box; }
      .page > * { max-width: 1400px; margin-left:auto; margin-right:auto; }
      h2 { font-weight: 400; font-size: 20px; margin: 24px 4px 10px; }
      .grid { display:grid; grid-template-columns: repeat(auto-fill, minmax(min(440px, 100%), 1fr)); gap: 16px; align-items:start; }
      /* Eigene Karten statt <ha-card>: ha-card zeichnet sich verzögert, dadurch ging beim
         Neuzeichnen alle 5 s die Scrollposition verloren */
      .hcard { display:block; margin-bottom: 16px; overflow:hidden; color: var(--primary-text-color);
        background: var(--ha-card-background, var(--card-background-color, #1c1c1c));
        border-radius: var(--ha-card-border-radius, 12px);
        border: var(--ha-card-border-width, 1px) solid var(--ha-card-border-color, var(--divider-color, #333));
        box-shadow: var(--ha-card-box-shadow, none); }
      .grid .hcard { margin-bottom: 0; }
      .card { padding: 0; }
      .muted { color: var(--mx-muted); }
      .small { font-size: 12.5px; }
      .warn { color: var(--warning-color); }

      /* Kopf */
      .dh { display:flex; align-items:center; gap:12px; padding:16px 18px 10px; }
      .ic { width:40px; height:40px; border-radius:50%; flex:none; display:inline-flex; align-items:center; justify-content:center;
        background: color-mix(in srgb, var(--mx-accent) 14%, transparent); color: var(--mx-accent); }
      .ic.heat { background: color-mix(in srgb, #e8743b 18%, transparent); color: #e8743b; }
      .dh .t { flex:1; min-width:0; }
      .n { font-weight:600; font-size:17px; }
      .k { color: var(--mx-muted); font-size:12.5px; margin-top:1px; }
      input.name { font: inherit; font-weight:600; font-size:17px; color: inherit; background:none; border:1px solid transparent; border-radius:6px;
        padding:2px 6px; margin-left:-7px; width:100%; box-sizing:border-box; }
      input.name:hover { border-color: var(--mx-div); }
      input.name:focus { outline:none; border-color: var(--mx-accent); background: var(--mx-card); }
      .big { text-align:right; flex:none; }
      .big .now { font-size:26px; font-weight:300; line-height:1; }

      /* Tabs */
      .tabs { display:flex; gap:2px; padding:0 12px; border-bottom:1px solid var(--mx-div); overflow-x:auto; scrollbar-width:none; }
      .tabs::-webkit-scrollbar { display:none; }
      .tab { border:0; background:none; padding:10px 12px; font: inherit; font-size:14px; color: var(--mx-muted); border-bottom:2px solid transparent;
        white-space:nowrap; display:inline-flex; gap:6px; align-items:center; cursor:pointer; margin-bottom:-1px; }
      .tab ha-icon { --mdc-icon-size:18px; }
      .tab.on { color: var(--mx-accent); border-color: var(--mx-accent); font-weight:500; }
      .body { padding: 12px 18px 16px; box-sizing:border-box; }
      .stack { display:grid; grid-template-columns: minmax(0, 1fr); }
      .stack > .body { min-width:0; }
      .stack > .body { grid-area: 1 / 1; }
      .stack > .body.off { visibility:hidden; pointer-events:none; }

      /* Zeilen */
      .row { display:flex; align-items:center; gap:12px; padding:9px 0; border-bottom:1px solid color-mix(in srgb, var(--mx-div) 55%, transparent); }
      .row:last-of-type { border-bottom:0; }
      .row .l { flex:1; min-width:0; font-size:14px; }
      .row .l small { display:block; color: var(--mx-muted); font-size:12px; margin-top:1px; overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }
      .row .v { display:flex; align-items:center; gap:8px; font-size:14px; text-align:right; }
      .valve { width:80px; height:6px; border-radius:3px; background: var(--mx-div); overflow:hidden; }
      .valve > div { height:100%; background:#e8743b; }
      .chip { display:inline-block; border-radius:999px; padding:1px 9px; font-size:12px; font-weight:500; vertical-align:middle; }
      .chip.ok { background: color-mix(in srgb, var(--success-color) 16%, transparent); color: var(--success-color); }
      .chip.warn { background: color-mix(in srgb, var(--warning-color) 18%, transparent); color: var(--warning-color); }
      .chip.bad { background: color-mix(in srgb, var(--error-color) 16%, transparent); color: var(--error-color); }

      /* Bedienelemente */
      select, input[type=text] { font: inherit; font-size:14px; padding:7px 12px; border-radius:999px; border:1px solid var(--mx-div); background: var(--mx-card); color: var(--primary-text-color); }
      .btn { font: inherit; font-size:14px; font-weight:500; cursor:pointer; padding:7px 16px; border-radius:999px; border:1px solid var(--mx-accent); background:transparent; color: var(--mx-accent); white-space:nowrap; }
      .btn.p { background: var(--mx-accent); color: var(--text-primary-color, #fff); }
      .btn.sm { padding:5px 14px; font-size:13px; }
      .btn.danger { border-color: var(--error-color); color: var(--error-color); }
      .btn:disabled { opacity:.45; cursor:default; }
      .foot { display:flex; gap:8px; flex-wrap:wrap; align-items:center; margin-top:14px; }
      .foot a { text-decoration:none; }
      .grow { flex:1; }
      .note .btn { flex:none; }
      .note { margin-top:10px; padding:8px 12px; border-radius:10px; font-size:13px; background: color-mix(in srgb, var(--mx-accent) 10%, transparent); display:flex; gap:6px; align-items:center; }
      .note ha-icon { --mdc-icon-size:16px; }
      .note.bad { background: color-mix(in srgb, var(--error-color) 12%, transparent); color: var(--error-color); }
      .note.warn { background: color-mix(in srgb, var(--warning-color) 14%, transparent); }
      .note.ok { background: color-mix(in srgb, var(--success-color) 14%, transparent); color: var(--success-color); }
      .hint { font-size:12.5px; color: var(--mx-muted); margin:4px 0 2px; }
      .hint.center { text-align:center; margin-top:10px; }

      /* Verknüpfungen */
      .sect { padding: 4px 0 10px; }
      .sect + .sect { border-top:1px solid color-mix(in srgb, var(--mx-div) 55%, transparent); padding-top: 12px; }
      h4 { display:flex; align-items:center; gap:8px; margin:8px 0 12px; font-size:14.5px; font-weight:500; }
      h4:first-child { margin-top:4px; }
      h4 ha-icon { --mdc-icon-size:18px; color: var(--mx-muted); }
      .item { display:flex; align-items:center; gap:12px; padding:12px 14px; margin-bottom:10px; border-radius:12px; background: var(--secondary-background-color); line-height:1.4; }
      .item .info { flex:1; min-width:0; font-size:14px; }
      .item .eid { color: var(--mx-muted); font-size:12px; white-space:nowrap; overflow:hidden; text-overflow:ellipsis; margin-top:2px; }
      .pick { display:flex; gap:8px; align-items:center; margin:6px 0 8px; }
      .pick select { flex:1; min-width:0; }

      /* Wochenprogramm (wie eq3_max) */
      .week { display:grid; grid-template-columns: 26px 1fr; gap:7px 8px; align-items:center; font-size:12.5px; margin-top:4px; }
      .dl { color: var(--mx-muted); }
      .bar { display:flex; height:24px; border-radius:6px; overflow:hidden; cursor:pointer; border:0; padding:0; outline:2px solid transparent; outline-offset:2px; background: var(--mx-div); }
      .bar.sel { outline-color: var(--mx-accent); }
      .bar.writing { opacity:.55; }
      .bar span { display:flex; align-items:center; justify-content:center; font-size:11px; color:#fff; font-weight:500; overflow:hidden; }
      .bar.assumed { opacity:.35; }
      .bar.assumed.sel { opacity:.6; }
      .legend { display:inline-block; width:18px; height:10px; border-radius:3px; background: linear-gradient(90deg, hsl(202,66%,54%), hsl(170,66%,54%), hsl(42,66%,54%), hsl(22,66%,54%)); opacity:.35; vertical-align:middle; margin-right:4px; }
      .axis { display:flex; justify-content:space-between; font-size:10.5px; color: var(--mx-muted); grid-column:2; }
      .edit { margin-top:16px; border:1px solid var(--mx-div); border-radius:14px; padding:12px 14px; }
      .edit h4 { margin:0 0 8px; flex-wrap:wrap; }
      .pt { display:flex; align-items:center; gap:8px; padding:5px 0; font-size:14px; }
      .pt .from { width:44px; color: var(--mx-muted); font-variant-numeric: tabular-nums; }
      .pt .dash { color: var(--mx-muted); }
      .pt .time { display:inline-flex; align-items:center; gap:2px; width:auto; }
      .tsel { font: inherit; font-size:14px; padding:3px 2px; border-radius:6px; border:1px solid var(--mx-div); background: var(--mx-card); color: inherit; }
      .st { display:inline-flex; align-items:center; border:1px solid var(--mx-div); border-radius:999px; margin-left:auto; }
      .st button { border:0; background:none; color: inherit; width:32px; height:32px; font-size:18px; cursor:pointer; border-radius:50%; }
      .st button:disabled { opacity:.35; cursor:default; }
      .st span { min-width:64px; text-align:center; font-weight:500; font-size:14px; }
      .del, .delph { border:0; background:none; color: var(--mx-muted); cursor:pointer; font-size:18px; width:28px; flex:none; }
      .link.danger { color: var(--error-color); padding:0; }
      select { box-sizing:border-box; max-width:100%; }
      .link { border:0; background:none; color: var(--mx-accent); cursor:pointer; font: inherit; font-size:13px; padding:6px 0; }
      .days { display:flex; gap:5px; flex-wrap:wrap; align-items:center; margin-top:10px; font-size:12.5px; color: var(--mx-muted); }
      .days > span { margin-right:4px; }
      .d { border:1px solid var(--mx-div); border-radius:999px; padding:4px 10px; font: inherit; font-size:12.5px; background:none; color: var(--primary-text-color); cursor:pointer; }
      .d.on { background: var(--mx-accent); border-color: var(--mx-accent); color: var(--text-primary-color, #fff); }
      select.copy { max-width: 220px; }
      label.partners { display:flex; gap:8px; align-items:center; margin-top:10px; font-size:13px; color: var(--mx-muted); cursor:pointer; }
      label.partners input { width:18px; height:18px; accent-color: var(--mx-accent); }

      /* Dialog (Tag bearbeiten) */
      .backdrop { position:fixed; inset:0; background: rgba(0,0,0,.5); z-index:10; }
      .dlg { position:fixed; z-index:11; left:50%; top:50%; transform:translate(-50%,-50%); width:min(520px, 94vw); max-height:88vh;
        display:flex; flex-direction:column; background: var(--mx-card); border-radius:22px; box-shadow: 0 10px 40px rgba(0,0,0,.5); color: var(--primary-text-color); }
      .grab { width:40px; height:4px; border-radius:2px; background: var(--mx-div); margin:8px auto 0; display:none; }
      .dlg-h { display:flex; align-items:center; gap:12px; padding:16px 18px 8px; }
      .dlg-h .t { flex:1; min-width:0; }
      .x { border:0; background:none; color: var(--mx-muted); font-size:26px; cursor:pointer; width:36px; height:36px; border-radius:50%; }
      .dlg-b { padding: 4px 18px 8px; overflow-y:auto; flex:1; }
      .dlg-f { display:flex; gap:8px; flex-wrap:wrap; align-items:center; padding:12px 18px 16px; border-top:1px solid var(--mx-div); }
      .dayprev { display:flex; height:26px; border-radius:6px; overflow:hidden; margin:6px 0 4px; }
      .dayprev span { display:flex; align-items:center; justify-content:center; font-size:11px; color:#fff; font-weight:500; overflow:hidden; }
      .dlg-b .axis { margin-bottom:10px; }

      /* Funkbrücke */
      .airtime { display:flex; justify-content:space-between; font-size:14px; }
      .meter { height:8px; background: var(--mx-div); border-radius:4px; overflow:hidden; margin:8px 0; }
      .meter > div { height:100%; }

      /* Telegramme */
      .tablewrap { overflow-x:auto; }
      table { width:100%; border-collapse:collapse; font-size:13px; }
      th, td { text-align:left; padding:6px 8px; border-bottom:1px solid var(--mx-div); white-space:nowrap; }
      th { color: var(--mx-muted); font-weight:500; }
      .mono { font-family: monospace; }

      @media (max-width: 600px) {
        .page { padding: 8px; }
        h2 { margin: 18px 6px 8px; }
        .dh { padding: 14px 14px 8px; }
        .body { padding: 10px 14px 14px; }
        .tabs { padding: 0 6px; }
        .tab { padding: 10px 10px; }
        .tab span { display:none; }
        .tab.on span { display:inline; }
        .foot .btn { flex: 1 1 auto; }
        .foot .grow { display:none; }
        .col-data { display:none; }
        select.copy { max-width:100%; width:100%; flex: 1 1 100%; }
        .st span { min-width:58px; }
        .dlg { left:0; right:0; top:auto; bottom:0; transform:none; width:100%; max-height:92vh; border-radius:22px 22px 0 0; }
        .grab { display:block; }
        .dlg-f .btn { flex:1 1 auto; }
        .dlg-f .grow { display:none; }
      }
    `;
  }
}

customElements.define("esphome-max-panel", EsphomeMaxPanel);
