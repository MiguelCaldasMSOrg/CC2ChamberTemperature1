#pragma once

namespace WebConsole {
// The same-origin page sends bearer-authenticated HTTP requests and polls status;
// it does not rely on browser WebSocket authentication or persist the token.
inline constexpr char kPage[] = R"HTML(<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="referrer" content="no-referrer">
<title>Chamber heater</title>
<style>
body{font:16px system-ui,sans-serif;max-width:38rem;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}
section{border:1px solid #555;border-radius:.5rem;padding:1rem;margin:1rem 0}
button,input{font:inherit;padding:.65rem;margin:.25rem;border-radius:.35rem}
button{min-width:6rem}label{display:block;margin:.5rem 0}output{white-space:pre-wrap}
</style>
<h1>Chamber heater</h1>
<section>
<label>Bearer token <input id="token" type="password" autocomplete="off" spellcheck="false"></label>
<button id="connect">Connect</button>
<output id="message">Enter the configured bearer token.</output>
</section>
<section>
<h2>Status</h2>
<output id="status">Not connected</output>
</section>
<section>
<h2>Controls</h2>
<label>Setpoint °C <input id="setpoint" type="number" min="20" max="90" step="0.1" value="45"></label>
<button data-action="setpoint">Set</button>
<button data-action="start">Start</button>
<button data-action="stop">Stop</button>
<button data-action="reset">Reset</button>
</section>
<script>
(() => {
  const token = document.getElementById('token');
  const status = document.getElementById('status');
  const message = document.getElementById('message');
  let connected = false;
  async function request(path, method = 'GET', body = undefined) {
    const headers = { Authorization: 'Bearer ' + token.value.trim() };
    if (body !== undefined) headers['Content-Type'] = 'application/json';
    const response = await fetch(path, {
      method, headers, body, cache: 'no-store', credentials: 'same-origin'
    });
    const text = await response.text();
    if (!response.ok) throw new Error(text || ('HTTP ' + response.status));
    return text ? JSON.parse(text) : {};
  }
  async function refresh() {
    if (!connected || !token.value) return;
    try {
      const s = await request('/api/status');
      status.textContent = [
        'State: ' + s.state, 'Temperature: ' + s.temperature + ' °C',
        'Setpoint: ' + s.setpoint + ' °C', 'Output: ' + s.output,
        'Faults: ' + s.faults, 'Remote enabled: ' + s['remote-enabled'],
        'Uptime: ' + s.uptime + ' ms', 'Time valid: ' + s['time-valid'],
        'UTC: ' + (s.utc || 'not set')
      ].join('\n');
      message.textContent = '';
    } catch (e) { connected = false; message.textContent = e.message; }
  }
  async function act(name) {
    try {
      const body = name === 'setpoint'
        ? JSON.stringify({ value: Number(document.getElementById('setpoint').value) })
        : undefined;
      const result = await request('/api/' + name, 'POST', body);
      message.textContent = result.result || 'Request accepted';
      await refresh();
    } catch (e) { message.textContent = e.message; }
  }
  document.querySelectorAll('[data-action]').forEach(button =>
    button.addEventListener('click', () => act(button.dataset.action)));
  document.getElementById('connect').addEventListener('click', () => {
    connected = true;
    refresh();
  });
  window.setInterval(refresh, 1000);
})();
</script>
</html>)HTML";
}
