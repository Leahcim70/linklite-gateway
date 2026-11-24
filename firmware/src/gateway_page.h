#pragma once
#include <Arduino.h>

const char GATEWAY_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="de">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>Linklite Gateway</title>
  <style>
    :root { color-scheme: light; font: 16px/1.5 system-ui, sans-serif; color: #222631; background: #f5f4f0; --accent: #5650d6; --light: #b5b6c3; }
    * { box-sizing: border-box; }
    body { max-width: 1040px; margin: auto; padding: 40px 28px; }
    h1, h2, p { margin: 0; } h1 { font-size: 28px; letter-spacing: -1px; } h2 { font-size: 20px; letter-spacing: -.4px; }
    header { display: flex; justify-content: space-between; align-items: center; gap: 20px; margin-bottom: 36px; }
    .brand { display: flex; align-items: center; gap: 12px; }
    .brand-mark { display: grid; place-items: center; width: 42px; height: 42px; border-radius: 14px; background: #262936; color: white; font-size: 24px; }
    .eyebrow { font-size: 12px; text-transform: uppercase; letter-spacing: 1px; font-weight: 650; color: #6c7080; }
    #network { max-width: 280px; text-align: right; font-size: 12px; color: #606575; overflow-wrap: anywhere; }
    main { display: grid; grid-template-columns: .85fr 1.15fr; gap: 20px; }
    .card { background: white; border: 1px solid #e6e5e0; border-radius: 24px; padding: 28px; }
    .preview { background: #252833; color: #f6f6fa; display: flex; flex-direction: column; min-height: 460px; overflow: hidden; }
    .preview .eyebrow { color: #b7bbca; }
    .light-art { flex: 1; display: grid; place-items: center; min-height: 220px; }
    .light-ring { width: 170px; height: 170px; border: 13px solid var(--light); border-radius: 50%; box-shadow: 0 0 44px -6px var(--light), inset 0 0 40px -8px var(--light); opacity: .3; transition: border-color .2s, opacity .2s; }
    .preview[data-on=true] .light-ring { opacity: 1; }
    .preview[data-known=false] .light-ring { box-shadow: none; border-style: dashed; }
    #preview-level { font-size: 40px; letter-spacing: -2px; font-weight: 600; }
    #power-state { font-size: 14px; color: #d7d9e3; }
    .row { display: flex; align-items: center; justify-content: space-between; gap: 16px; }
    .section { margin-top: 28px; }
    button, input, select { font: inherit; }
    button { border: 1px solid #dfdfe7; border-radius: 12px; background: white; color: #343845; padding: 11px 16px; cursor: pointer; font-weight: 550; min-height: 44px; }
    button:hover:not(:disabled) { background: #f0effa; border-color: #bdb9ee; }
    button:disabled { opacity: .45; cursor: default; }
    button.primary { background: var(--accent); color: white; border-color: var(--accent); }
    button.primary:hover:not(:disabled) { background: #4540b7; }
    button.quiet { background: transparent; border-color: transparent; color: #646879; }
    button.danger { color: #a53b45; }
    :focus-visible { outline: 3px solid #8983eb; outline-offset: 3px; }
    label { display: block; font-size: 14px; font-weight: 600; }
    select, input[type=text], input[type=password] { width: 100%; border: 1px solid #dfdfe7; background: #fafafa; border-radius: 12px; padding: 12px; color: inherit; margin-top: 8px; }
    .power-buttons { display: flex; gap: 6px; background: #f3f3f7; padding: 5px; border-radius: 15px; margin-top: 16px; }
    .power-buttons button { flex: 1; background: transparent; border-color: transparent; }
    .power-buttons button[aria-pressed=true] { background: white; color: var(--accent); box-shadow: 0 2px 6px #24243812; }
    .color-row { display: flex; gap: 14px; align-items: center; margin-top: 12px; }
    input[type=color] { appearance: none; padding: 4px; width: 58px; height: 58px; border: 1px solid #dedee7; border-radius: 16px; background: white; cursor: pointer; }
    input[type=color]::-webkit-color-swatch-wrapper { padding: 0; }
    input[type=color]::-webkit-color-swatch { border: 0; border-radius: 11px; }
    input[type=color]::-moz-color-swatch { border: 0; border-radius: 11px; }
    #rgb-value { font-size: 12px; font-variant-numeric: tabular-nums; color: #737888; }
    #brightness-value { color: var(--accent); font-weight: 650; font-variant-numeric: tabular-nums; }
    input[type=range] { width: 100%; height: 32px; margin: 14px 0 0; accent-color: var(--accent); cursor: pointer; }
    .range-labels { display: flex; justify-content: space-between; font-size: 11px; color: #767b89; }
    #apply { width: 100%; margin-top: 22px; }
    .muted { color: #6b7080; font-size: 13px; } .error { color: #b03441; }
    #color-state { margin-top: 12px; min-height: 20px; }
    .management { display: flex; align-items: center; justify-content: space-between; gap: 12px; margin-top: 20px; padding: 18px 24px; }
    .actions { display: flex; gap: 8px; flex-wrap: wrap; }
    #result { min-height: 24px; margin: 16px 4px; font-size: 13px; }
    [role=status] { white-space: pre-wrap; overflow-wrap: anywhere; }
    dialog { width: min(480px, calc(100% - 32px)); border: 1px solid #e6e5e0; border-radius: 24px; padding: 28px; color: inherit; box-shadow: 0 24px 100px #14162d33; }
    dialog::backdrop { background: #1d203078; backdrop-filter: blur(4px); }
    dialog p { margin: 16px 0; font-size: 14px; color: #606575; }
    dialog .error { color: #b03441; }
    #candidates { list-style: none; padding: 0; } #candidates button { width: 100%; margin-bottom: 8px; overflow-wrap: anywhere; }
    #setup { border: 1px solid #e6e5e0; border-radius: 24px; padding: 24px; margin-top: 20px; }
    #setup button, #setup p, #setup label { margin-top: 16px; }
    [hidden] { display: none !important; }
    @media (max-width: 640px) {
      body { padding: 22px 16px; } header { margin-bottom: 24px; align-items: flex-start; }
      h1 { font-size: 24px; } #network { max-width: 140px; font-size: 11px; }
      main { grid-template-columns: 1fr; gap: 14px; } .card { padding: 22px; border-radius: 20px; }
      .preview { min-height: 0; display: grid; grid-template-columns: 1fr 100px; gap: 6px; }
      .light-art { grid-column: 2; grid-row: 1 / 4; min-height: 100px; } .light-ring { width: 78px; height: 78px; border-width: 7px; }
      #preview-level { font-size: 32px; } #power-state { font-size: 12px; }
      .management { flex-wrap: wrap; padding: 18px; } .management .actions { width: 100%; } .management button { flex: 1; font-size: 13px; }
    }
    @media (prefers-reduced-motion: reduce) { * { transition: none !important; } }
  </style>
</head>
<body>
  <header>
    <div class="brand"><span class="brand-mark" aria-hidden="true">L</span><div><h1>Linklite</h1><p class="eyebrow">Bluetooth-Gateway</p></div></div>
    <p id="network">WLAN-Status wird geladen …</p>
  </header>
  <main>
    <section id="preview" class="card preview" data-known="false" aria-label="Aktueller Lichtzustand">
      <p class="eyebrow">Dein Licht</p>
      <div class="light-art" aria-hidden="true"><div class="light-ring"></div></div>
      <p id="preview-level">—</p>
      <p id="power-state" role="status">Bandzustand wird geladen …</p>
    </section>
    <section class="card" aria-label="Licht steuern">
      <div class="row"><label for="light">Lichtband</label><button id="read" class="quiet" disabled>↻ Aktualisieren</button></div>
      <select id="light" disabled></select>
      <div class="power-buttons" role="group" aria-label="Schaltzustand">
        <button id="on" aria-pressed="false" disabled>Einschalten</button>
        <button id="off" aria-pressed="false" disabled>Ausschalten</button>
      </div>
      <div id="color-controls" hidden>
        <div class="section"><label for="color">Farbe</label>
          <div class="color-row"><input type="color" id="color" disabled><div><p>Wähle deinen Farbton</p><span id="rgb-value"></span></div></div>
        </div>
        <div class="section">
          <div class="row"><label for="brightness">Helligkeit</label><output id="brightness-value" for="brightness">—</output></div>
          <input id="brightness" type="range" min="1" max="100" step="1" disabled>
          <div class="range-labels" aria-hidden="true"><span>1 %</span><span>100 %</span></div>
        </div>
        <button id="apply" class="primary" disabled>Änderungen übernehmen</button>
      </div>
      <p id="color-state" class="muted"></p>
      <button id="configure" hidden>Einrichtung fortsetzen</button>
    </section>
  </main>
  <section class="card management" aria-label="Bänder verwalten">
    <div><h2>Deine Bänder</h2><p class="muted">Verbinden und verwalten</p></div>
    <div class="actions"><button id="add">+ Band koppeln</button><button id="remove" class="quiet danger" disabled>Entkoppeln</button></div>
  </section>
  <p id="result" role="status" aria-live="polite"></p>

  <dialog id="pair-dialog" aria-labelledby="pair-title">
    <h2 id="pair-title">Neues Band koppeln</h2>
    <p>Versetze das neue Band in den Kopplungsmodus. Es muss blinken und darf nicht mehr mit einer anderen Steuerung gekoppelt sein.</p>
    <button id="scan" class="primary">Bänder suchen</button>
    <p id="pair-status" role="status" aria-live="polite"></p>
    <ul id="candidates"></ul>
    <button id="pair-close">Schließen</button>
  </dialog>

  <dialog id="remove-dialog" aria-labelledby="remove-title">
    <h2 id="remove-title">Band entkoppeln</h2>
    <p id="remove-description"></p>
    <p>Das Band wird zurückgesetzt und kann danach neu gekoppelt werden. Es muss eingeschaltet und erreichbar sein.</p>
    <p id="remove-status" role="status" aria-live="polite"></p>
    <div class="actions">
      <button id="remove-cancel">Abbrechen</button>
      <button id="remove-confirm" class="danger">Jetzt entkoppeln</button>
    </div>
  </dialog>

  <fieldset id="setup" hidden>
    <legend>2,4-GHz-WLAN einrichten</legend>
    <form id="wifi">
      <label for="ssid">Netzwerkname</label>
      <input id="ssid" type="text" required maxlength="32" autocomplete="off">
      <label for="password">WLAN-Passwort</label>
      <input id="password" type="password" minlength="8" maxlength="63" required autocomplete="new-password">
      <button>Verbinden und speichern</button>
    </form>
    <p>Nach erfolgreicher Verbindung zurück ins Heim-WLAN wechseln und die oben angezeigte IP-Adresse öffnen.</p>
  </fieldset>

  <script>
    const byId = id => document.getElementById(id);
    const pairDialog = byId('pair-dialog');
    const removeDialog = byId('remove-dialog');
    let lights = [];
    let busy = false;
    let refreshPromise = null;
    let dirty = false;
    let currentState = null;
    let removeNumber = null;
    let colorChannels = null;
    let colorPeak = 0;
    let brightnessDirty = false;

    function showBrightness(value) {
      byId('brightness').value = value;
      byId('brightness-value').textContent = value + ' %';
      byId('brightness').setAttribute('aria-valuetext', value + ' Prozent');
    }

    function hexColor(channels) {
      return '#' + channels.map(channel => channel.toString(16).padStart(2, '0')).join('');
    }

    function draftColor() {
      const peak = Number(byId('brightness').value) * 255 / 100;
      // Retain the readback precision until the brightness slider is edited.
      const target = brightnessDirty ? peak : colorPeak;
      return colorChannels.map(channel => Math.round(channel * target));
    }

    const ALL = 'all';
    const selection = () => byId('light').value;
    const selectedNumber = () => Number(selection());
    const targets = () => selection() === ALL ? lights.map(light => light.number) : [selectedNumber()];

    // Sends to each selected band; for "all" a failing band does not stop the others.
    async function sendToTargets(path, body) {
      const failed = [];
      for (const light of targets()) {
        try {
          await api(path, {...body, light});
        } catch (error) {
          if (selection() !== ALL) throw error;
          failed.push(light);
        }
      }
      return failed;
    }

    function confirmTargets(failed, successText) {
      if (failed.length) throw Error(`Band ${failed.join(', ')} hat nicht bestätigt.`);
      message(successText);
    }
    const pause = ms => new Promise(resolve => setTimeout(resolve, ms));

    function message(text, failed = false, target = 'result') {
      const element = byId(target);
      element.textContent = text;
      element.classList.toggle('error', failed);
    }

    async function api(path, body) {
      const response = await fetch(path, {
        method: body === undefined ? 'GET' : 'POST',
        headers: body === undefined ? {} : {'Content-Type': 'application/json', 'X-Linklite': '1'},
        body: body === undefined ? undefined : JSON.stringify(body),
        signal: AbortSignal.timeout(30000)
      });
      const data = await response.json();
      if (!response.ok) {
        const descriptions = {
          401: 'Anmeldung erforderlich. Bitte die Seite neu öffnen.',
          409: 'Bluetooth ist gerade beschäftigt. Bitte kurz warten.',
          502: 'Das Band hat nicht geantwortet. Bitte Stromversorgung und Reichweite prüfen.'
        };
        throw Error(descriptions[response.status] || data.error || `Anfrage fehlgeschlagen (${response.status}).`);
      }
      return data;
    }

    function updateControls() {
      const light = lights.find(item => String(item.number) === selection());
      const any = !!light || (selection() === ALL && lights.length > 0);
      const hasColor = currentState?.light === selection() && currentState.rgb !== null;
      const unavailable = {light: !lights.length, on: !any, off: !any, read: !any,
        remove: !light, color: !hasColor, brightness: !hasColor, apply: !hasColor || !dirty};
      document.querySelectorAll('button, select, input').forEach(element => {
        const disabled = busy || !!unavailable[element.id];
        if (element.disabled !== disabled) element.disabled = disabled;
      });
      byId('color-controls').hidden = !hasColor;
      byId('configure').hidden = !light || light.configured;
    }

    function clearState(text) {
      currentState = null;
      dirty = false;
      brightnessDirty = false;
      colorChannels = null;
      byId('preview').dataset.known = 'false';
      byId('preview').dataset.on = 'false';
      byId('preview-level').textContent = '—';
      for (const action of ['on', 'off']) byId(action).setAttribute('aria-pressed', 'false');
      byId('power-state').textContent = text;
      byId('color-state').textContent = '';
      byId('rgb-value').textContent = '';
      updateControls();
    }

    // "all": power summarized over the answering bands, color from the first band that reports one.
    async function readTargets() {
      if (selection() !== ALL) {
        const state = await api('/api/state?light=' + selectedNumber());
        return {light: selection(), on: state.on, rgb: state.rgb, onCount: state.on ? 1 : 0, answered: 1,
          text: state.on ? 'Band ist eingeschaltet.' : 'Band ist ausgeschaltet.'};
      }
      const states = [];
      let lastError = null;
      for (const light of targets()) {
        try { states.push(await api('/api/state?light=' + light)); } catch (error) { lastError = error; }
      }
      if (!states.length) throw lastError || Error('Kein Band gekoppelt.');
      const onCount = states.filter(state => state.on).length;
      const missing = targets().length - states.length;
      const text = (onCount ? `${onCount} von ${targets().length} Bändern eingeschaltet.` : 'Alle Bänder sind ausgeschaltet.') +
        (missing ? ` ${missing} nicht erreichbar.` : '');
      return {light: ALL, on: onCount > 0, rgb: states.find(state => state.rgb)?.rgb ?? null,
        onCount, answered: states.length, text};
    }

    async function readState(preserveEdits = false) {
      const selected = selection();
      if (!selected) return clearState('Kein Band gekoppelt.');
      try {
        const state = await readTargets();
        if (selected !== selection() || (preserveEdits && dirty)) return;
        currentState = state;
        dirty = false;
        brightnessDirty = false;
        byId('preview').dataset.on = String(state.on);
        byId('preview').dataset.known = String(!!state.rgb);
        byId('on').setAttribute('aria-pressed', String(state.onCount === state.answered));
        byId('off').setAttribute('aria-pressed', String(state.onCount === 0));
        byId('power-state').textContent = state.text;
        if (state.rgb) {
          const channels = [state.rgb.r, state.rgb.g, state.rgb.b];
          colorPeak = Math.max(...channels);
          colorChannels = colorPeak ? channels.map(channel => channel / colorPeak) : [1, 1, 1];
          byId('color').value = hexColor(colorChannels.map(channel => Math.round(channel * 255)));
          // Black can be reported by other models, but this strip clamps zero writes.
          byId('brightness').min = colorPeak ? '1' : '0';
          showBrightness(colorPeak ? Math.max(1, Math.round(colorPeak * 100 / 255)) : 0);
          byId('preview-level').textContent = byId('brightness-value').textContent;
          byId('preview').style.setProperty('--light', hexColor(channels));
          byId('rgb-value').textContent = 'RGB ' + channels.join(', ');
          byId('color-state').textContent = colorPeak ? 'Farbe und Helligkeit vom Band gelesen.' : 'Helligkeit ist 0 %. Zum Aufhellen Farbe wählen; sonst wird Weiß verwendet.';
        } else {
          byId('preview-level').textContent = '—';
          byId('color-state').textContent = 'Das Band liefert derzeit keine Farbe zurück.';
        }
      } catch (error) {
        if (selected !== selection() || (preserveEdits && dirty)) return;
        clearState('Bandzustand nicht verfügbar.');
        throw error;
      } finally {
        updateControls();
      }
    }

    async function loadLights(preferred) {
      const data = await api('/api/lights');
      preferred = String(preferred ?? selection());
      if (JSON.stringify(lights) !== JSON.stringify(data.lights)) {
        lights = data.lights;
        byId('light').replaceChildren(...(lights.length ? [new Option('Alle Bänder', ALL)] : []), ...lights.map(light =>
          new Option(`Band ${light.number}${light.configured ? '' : ' – Einrichtung unvollständig'}`, light.number)));
      }
      if ([...byId('light').options].some(option => option.value === preferred)) byId('light').value = preferred;
      if (!lights.length || currentState?.light !== selection()) {
        clearState(lights.length ? 'Bandzustand wird geladen …' : 'Kein Band gekoppelt.');
      } else {
        updateControls();
      }
    }

    async function readInfo() {
      const info = await api('/api/info');
      byId('network').textContent = info.connected
        ? `WLAN verbunden${info.ssid ? ' mit ' + info.ssid : ''}: http://${info.ip}`
        : 'WLAN noch nicht verbunden.';
      byId('setup').hidden = !info.setup;
    }

    async function perform(action, target = 'result') {
      if (refreshPromise) await refreshPromise;
      if (busy) return;
      busy = true;
      updateControls();
      message('Bitte warten …', false, target);
      try {
        await action();
      } catch (error) {
        message(error.name === 'TimeoutError'
          ? 'Zeitüberschreitung. Bitte den Zustand aktualisieren, bevor du den Befehl erneut sendest.'
          : error.message, true, target);
      } finally {
        busy = false;
        updateControls();
      }
    }

    async function waitForJob(job) {
      const deadline = Date.now() + 300000;
      while (job.state === 'running') {
        if (Date.now() > deadline) throw Error('Die Bluetooth-Aktion dauert länger als erwartet. Sie läuft im Gateway weiter. Bitte die Seite später neu laden.');
        await pause(750);
        const next = await api('/api/job');
        if (next.id !== job.id) throw Error('Eine andere Aktion oder ein Neustart wurde erkannt. Bitte die Seite neu laden.');
        job = next;
      }
      return job;
    }

    async function runJob(path, body) {
      return waitForJob(await api(path, body));
    }

    async function finishJob(job, successText) {
      await loadLights(job.light);
      if (!job.ok) throw Error(job.error || 'Die Aktion konnte nicht abgeschlossen werden.');
      message(successText);
      try {
        await readState();
      } catch (error) {
        message(successText + ' ' + error.message, true);
      }
    }

    byId('light').onchange = () => {
      clearState('Bandzustand wird geladen …');
      perform(async () => { await readState(); message(''); });
    };
    byId('read').onclick = () => perform(async () => { await loadLights(); await readState(); message('Zustand aktualisiert.'); });
    for (const action of ['on', 'off']) {
      byId(action).onclick = () => perform(async () => {
        const failed = await sendToTargets('/api/power', {on: action === 'on'});
        await readState();
        confirmTargets(failed, 'Schaltzustand bestätigt.');
      });
    }
    function markEdited() {
      dirty = true;
      byId('color-state').textContent = 'Änderungen noch nicht gesendet.';
      updateControls();
    }
    byId('color').oninput = () => {
      const hex = byId('color').value;
      const channels = [1, 3, 5].map(offset => parseInt(hex.slice(offset, offset + 2), 16));
      const peak = Math.max(...channels);
      colorChannels = peak ? channels.map(channel => channel / peak) : [1, 1, 1];
      if (!peak) {
        brightnessDirty = true;
        showBrightness(1);
      }
      markEdited();
    };
    byId('brightness').oninput = () => {
      brightnessDirty = true;
      showBrightness(Number(byId('brightness').value));
      markEdited();
    };
    byId('apply').onclick = () => perform(async () => {
      const [r, g, b] = draftColor();
      const failed = await sendToTargets('/api/rgb', {r, g, b});
      await readState();
      confirmTargets(failed, 'Farbe und Helligkeit bestätigt.');
    });

    byId('add').onclick = () => {
      byId('candidates').replaceChildren();
      message('', false, 'pair-status');
      pairDialog.showModal();
    };
    byId('pair-close').onclick = () => pairDialog.close();
    byId('scan').onclick = () => perform(async () => {
      byId('candidates').replaceChildren();
      message('Suche nach Bändern im Kopplungsmodus …', false, 'pair-status');
      const job = await runJob('/api/scan', {});
      if (!job.ok) throw Error(job.error);
      message(job.devices.length ? 'Wähle das Band aus, das du koppeln möchtest.' : 'Kein Band gefunden. Bitte Kopplungsmodus und Stromversorgung prüfen.', false, 'pair-status');
      for (const device of job.devices) {
        const item = document.createElement('li');
        const button = document.createElement('button');
        button.textContent = `${device.address} · ${device.rssi} dBm – Koppeln`;
        button.disabled = busy;
        button.onclick = () => perform(async () => {
          message('Band wird gekoppelt. Bitte eingeschaltet lassen …', false, 'pair-status');
          const result = await runJob('/api/pair', {address: device.address});
          await finishJob(result, `Band ${result.light} wurde gekoppelt.`);
          pairDialog.close();
        }, 'pair-status');
        item.append(button);
        byId('candidates').append(item);
      }
    }, 'pair-status');
    byId('configure').onclick = () => perform(async () => {
      message('Einrichtung wird fortgesetzt. Bitte eingeschaltet lassen …');
      const job = await runJob('/api/configure', {light: selectedNumber()});
      await finishJob(job, 'Einrichtung abgeschlossen.');
    });

    byId('remove').onclick = () => {
      removeNumber = selectedNumber();
      byId('remove-description').textContent = `Band ${removeNumber} wirklich entkoppeln?`;
      message('', false, 'remove-status');
      removeDialog.showModal();
    };
    byId('remove-cancel').onclick = () => removeDialog.close();
    byId('remove-confirm').onclick = () => perform(async () => {
      message('Band wird zurückgesetzt …', false, 'remove-status');
      const job = await runJob('/api/remove', {light: removeNumber, confirm: true});
      await finishJob(job, `Band ${removeNumber} wurde entkoppelt.`);
      removeDialog.close();
    }, 'remove-status');
    for (const dialog of [pairDialog, removeDialog]) {
      dialog.addEventListener('cancel', event => { if (busy) event.preventDefault(); });
    }

    byId('wifi').onsubmit = event => {
      event.preventDefault();
      perform(async () => {
        await api('/api/wifi', {ssid: byId('ssid').value, password: byId('password').value});
        byId('password').value = '';
        message('WLAN gespeichert. Verbindung wird aufgebaut …');
      });
    };

    async function refresh() {
      const editing = document.activeElement?.matches('input, select');
      if (!busy && !dirty && !editing && !pairDialog.open && !removeDialog.open && !document.hidden) {
        refreshPromise = (async () => {
          try {
            await readInfo();
            const job = await api('/api/job');
            if (job.state === 'running') {
              busy = true;
              updateControls();
              message('Eine Bluetooth-Aktion läuft. Bitte warten …');
              await waitForJob(job);
            }
            await loadLights();
            await readState(true);
            if (byId('result').classList.contains('error')) message('');
          } catch (error) {
            message(error.message, true);
          } finally {
            busy = false;
            updateControls();
          }
        })();
        await refreshPromise;
        refreshPromise = null;
      }
      setTimeout(refresh, 15000);
    }
    refresh();
  </script>
</body>
</html>)HTML";
