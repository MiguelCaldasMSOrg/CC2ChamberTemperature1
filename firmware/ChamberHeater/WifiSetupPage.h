#pragma once

namespace WifiSetupPage {
// This page is served only by the temporary password-protected setup AP; its
// form submits credentials for local provisioning rather than remote control.
inline constexpr char kPage[] = R"HTML(<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="referrer" content="no-referrer">
<title>Chamber heater Wi-Fi setup</title>
<style>
body{font:16px system-ui,sans-serif;max-width:34rem;margin:2rem auto;padding:0 1rem;background:#111;color:#eee}
section{border:1px solid #555;border-radius:.5rem;padding:1rem}label{display:block;margin:1rem 0}
input,button{box-sizing:border-box;width:100%;font:inherit;padding:.7rem;border-radius:.35rem}
button{margin-top:1rem}
</style>
<h1>Chamber heater Wi-Fi setup</h1>
<section>
<p>Enter the network credentials. They are sent only over this password-protected setup network.</p>
<form method="post" action="/setup" autocomplete="off">
<label>Network name (SSID)<input name="ssid" maxlength="32" required></label>
<label>Network password<input name="password" type="password" minlength="8" maxlength="63" required></label>
<button type="submit">Save and connect</button>
</form>
</section>
</html>)HTML";
}
