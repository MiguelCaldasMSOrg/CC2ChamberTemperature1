#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_https_server.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/x509_crt.h>
#include "RemoteBridge.h"
#include "BearerAuth.h"
#include "ProvisionStore.h"
#include "RadioPlacement.h"
#include "ControllerSnapshot.h"
#include "HttpApi.h"
#include "WebConsole.h"
#include "DeviceCertificate.h"
#include "SetupForm.h"
#include "WifiSetupPage.h"

#if (defined(CONFIG_MBEDTLS_DEBUG) && CONFIG_MBEDTLS_DEBUG) || (defined(CONFIG_LOG_MAXIMUM_LEVEL) && CONFIG_LOG_MAXIMUM_LEVEL > 1)
#error "Wi-Fi provisioning requires the supported error-only logging configuration"
#endif

// Network setup, TLS and request handling stay in background workers; loop()
// only exchanges bounded jobs and reads snapshots. Provisioned secrets are
// displayed locally for setup, never written to request logs or echoed over USB.
class WifiService {
public:
  WifiService(RemoteBridge& bridge, ControllerSnapshotStore& snapshot): bridge_(bridge), snapshot_(snapshot) {
  }

  bool begin() {
    jobs_ = xQueueCreate(1, sizeof(Job));
    results_ = xQueueCreate(1, sizeof(bool));
    if (!jobs_ || !results_) {
      if (jobs_) {
        vQueueDelete(jobs_);
      }
      if (results_) {
        vQueueDelete(results_);
      }
      jobs_ = results_ = nullptr;
      return false;
    }
    if (xTaskCreatePinnedToCore(taskEntry, "wifi-manager", 6144, this, 1, nullptr, 1) == pdPASS) {
      return true;
    }
    vQueueDelete(jobs_);
    vQueueDelete(results_);
    jobs_ = results_ = nullptr;
    return false;
  }

  void setPowerAllowed(bool allowed) {
    portENTER_CRITICAL(&powerLock_);
    powerAllowed_ = allowed;
    portEXIT_CRITICAL(&powerLock_);
  }

  bool busy() {
    portENTER_CRITICAL(&jobLock_);
    const bool value = pending_;
    portEXIT_CRITICAL(&jobLock_);
    return value;
  }

  bool save(ProvisionFrame& frame) {
    if (!frame.complete()) {
      return false;
    }
    return enqueue(&frame);
  }

  bool erase() {
    return enqueue(nullptr);
  }

  bool takeResult(bool& success) {
    if (!results_ || xQueueReceive(results_, &success, 0) != pdTRUE) {
      return false;
    }
    portENTER_CRITICAL(&jobLock_);
    pending_ = false;
    portEXIT_CRITICAL(&jobLock_);
    return true;
  }

  bool copyScreenCredentials(char (&token)[BearerAuth::kTokenSize + 1], char (&pin)[45]) {
    portENTER_CRITICAL(&displayLock_);
    memcpy(token, displayToken_, sizeof(displayToken_));
    memcpy(pin, displayPin_, sizeof(displayPin_));
    const bool available = displayToken_[0] != '\0' && displayPin_[0] != '\0';
    portEXIT_CRITICAL(&displayLock_);
    return available;
  }

  bool copyOnboardingCredentials(char (&ssid)[17], char (&password)[33]) {
    portENTER_CRITICAL(&displayLock_);
    const bool active = setupActive_;
    if (active) {
      memcpy(ssid, setupSsid_, sizeof(setupSsid_));
      memcpy(password, setupPassword_, sizeof(setupPassword_));
    } else {
      memset(ssid, 0, sizeof(ssid));
      memset(password, 0, sizeof(password));
    }
    portEXIT_CRITICAL(&displayLock_);
    return active;
  }

private:
  enum class JobKind : uint8_t { PROVISION, ERASE, SETUP };

  struct Job {
    JobKind kind;
    ProvisionFrame* frame;
  };

  RemoteBridge& bridge_;
  ControllerSnapshotStore& snapshot_;
  QueueHandle_t jobs_ = nullptr;
  QueueHandle_t results_ = nullptr;
  portMUX_TYPE displayLock_ = portMUX_INITIALIZER_UNLOCKED;
  char displayToken_[BearerAuth::kTokenSize + 1] = {};
  char displayPin_[45] = {};
  char setupSsid_[17] = {};
  char setupPassword_[33] = {};
  char queuedSsid_[33] = {};
  char queuedPassword_[64] = {};
  bool setupActive_ = false;
  bool pending_ = false;
  portMUX_TYPE jobLock_ = portMUX_INITIALIZER_UNLOCKED;
  bool wifiInitialized_ = false;
  bool mdnsStarted_ = false;
  portMUX_TYPE powerLock_ = portMUX_INITIALIZER_UNLOCKED;
  bool powerAllowed_ = true;
  httpd_handle_t server_ = nullptr;
  httpd_handle_t bootstrapServer_ = nullptr;
  httpd_handle_t onboardingServer_ = nullptr;
  char ssid_[33] = {};
  char password_[64] = {};
  uint8_t cert_[4097] = {};
  uint8_t key_[4097] = {};
  size_t certLen_ = 0;
  size_t keyLen_ = 0;
  BearerAuth auth_;

  bool powerAllowed() {
    portENTER_CRITICAL(&powerLock_);
    const bool allowed = powerAllowed_;
    portEXIT_CRITICAL(&powerLock_);
    return allowed;
  }

  bool enqueue(ProvisionFrame* frame) {
    if (!jobs_) {
      return false;
    }
    Job job = {};
    job.kind = frame ? JobKind::PROVISION : JobKind::ERASE;
    job.frame = frame;
    portENTER_CRITICAL(&jobLock_);
    const bool queued = !pending_ && xQueueSend(jobs_, &job, 0) == pdTRUE;
    if (queued) {
      pending_ = true;
    }
    portEXIT_CRITICAL(&jobLock_);
    return queued;
  }

  bool enqueueNetwork(const char* ssid, const char* password) {
    if (!jobs_ || !ssid || !password) {
      return false;
    }
    Job job = {};
    job.kind = JobKind::SETUP;
    portENTER_CRITICAL(&jobLock_);
    bool queued = false;
    if (!pending_) {
      memcpy(queuedSsid_, ssid, strlen(ssid) + 1);
      memcpy(queuedPassword_, password, strlen(password) + 1);
      queued = xQueueSend(jobs_, &job, 0) == pdTRUE;
      if (queued) {
        pending_ = true;
      } else {
        wipe(queuedSsid_, sizeof(queuedSsid_));
        wipe(queuedPassword_, sizeof(queuedPassword_));
      }
    }
    portEXIT_CRITICAL(&jobLock_);
    return queued;
  }

  static void wipe(void* data, size_t length) {
    mbedtls_platform_zeroize(data, length);
  }

  bool publishScreenCredentials(const uint8_t* token) {
    char pin[45] = {};
    mbedtls_x509_crt certificate;
    mbedtls_x509_crt_init(&certificate);
    uint8_t publicKey[1024] = {};
    uint8_t digest[32] = {};
    size_t encodedLength = 0;
    const int parsed = mbedtls_x509_crt_parse(&certificate, cert_, certLen_ + 1);
    int publicKeyLength = parsed == 0 ? mbedtls_pk_write_pubkey_der(&certificate.pk, publicKey, sizeof(publicKey)) : -1;
    const bool fingerprintReady =
        publicKeyLength > 0 && mbedtls_sha256(publicKey + sizeof(publicKey) - publicKeyLength, static_cast<size_t>(publicKeyLength), digest, 0) == 0 && mbedtls_base64_encode(reinterpret_cast<uint8_t*>(pin), sizeof(pin) - 1, &encodedLength, digest, sizeof(digest)) == 0 && encodedLength == 44;
    if (fingerprintReady) {
      pin[encodedLength] = '\0';
    }
    mbedtls_x509_crt_free(&certificate);
    wipe(publicKey, sizeof(publicKey));
    wipe(digest, sizeof(digest));
    portENTER_CRITICAL(&displayLock_);
    wipe(displayToken_, sizeof(displayToken_));
    wipe(displayPin_, sizeof(displayPin_));
    if (fingerprintReady) {
      memcpy(displayToken_, token, BearerAuth::kTokenSize);
      memcpy(displayPin_, pin, sizeof(displayPin_));
    }
    portEXIT_CRITICAL(&displayLock_);
    wipe(pin, sizeof(pin));
    return fingerprintReady;
  }

  void clearScreenCredentials() {
    portENTER_CRITICAL(&displayLock_);
    wipe(displayToken_, sizeof(displayToken_));
    wipe(displayPin_, sizeof(displayPin_));
    portEXIT_CRITICAL(&displayLock_);
  }

  void clearOnboardingCredentials() {
    portENTER_CRITICAL(&displayLock_);
    wipe(setupSsid_, sizeof(setupSsid_));
    wipe(setupPassword_, sizeof(setupPassword_));
    setupActive_ = false;
    portEXIT_CRITICAL(&displayLock_);
  }

  void wipeCredentials() {
    wipe(ssid_, sizeof(ssid_));
    wipe(password_, sizeof(password_));
    wipe(cert_, sizeof(cert_));
    wipe(key_, sizeof(key_));
    auth_.clear();
    certLen_ = keyLen_ = 0;
    clearScreenCredentials();
  }

  static bool read(Preferences& prefs, const char* name, void* dst, size_t capacity, size_t& length) {
    length = prefs.getBytesLength(name);
    if (!length || length >= capacity || prefs.getBytes(name, dst, length) != length) {
      return false;
    }
    static_cast<uint8_t*>(dst)[length] = 0;
    return true;
  }

  bool generateToken(Preferences& prefs, uint8_t (&token)[BearerAuth::kTokenSize + 1]) {
    static constexpr char hex[] = "0123456789abcdef";
    uint8_t random[BearerAuth::kTokenSize / 2];
    esp_fill_random(random, sizeof(random));
    for (size_t i = 0; i < sizeof(random); ++i) {
      token[2 * i] = static_cast<uint8_t>(hex[random[i] >> 4]);
      token[2 * i + 1] = static_cast<uint8_t>(hex[random[i] & 0x0f]);
    }
    token[BearerAuth::kTokenSize] = '\0';
    const bool stored = prefs.putBytes("token", token, BearerAuth::kTokenSize) == BearerAuth::kTokenSize;
    wipe(random, sizeof(random));
    return stored;
  }

  bool generateCertificate(Preferences& prefs) {
    certLen_ = keyLen_ = 0;
    return DeviceCertificate::create(cert_, sizeof(cert_), certLen_, key_, sizeof(key_), keyLen_) && prefs.putBytes("servercert", cert_, certLen_) == certLen_ && prefs.putBytes("serverkey", key_, keyLen_) == keyLen_;
  }

  bool loadCredentials() {
    Preferences prefs;
    if (!prefs.begin("chamber-net", false)) {
      return false;
    }
    uint8_t token[BearerAuth::kTokenSize + 1] = {};
    size_t ssidLen = 0;
    size_t passwordLen = 0;
    size_t tokenLen = 0;
    const bool networkReady = read(prefs, "ssid", ssid_, sizeof(ssid_), ssidLen) && read(prefs, "password", password_, sizeof(password_), passwordLen) && passwordLen >= 8;
    if (!networkReady) {
      wipe(token, sizeof(token));
      prefs.end();
      return false;
    }
    bool identityReady = prefs.getUChar("identity", 0) == 1 && read(prefs, "servercert", cert_, sizeof(cert_), certLen_) && read(prefs, "serverkey", key_, sizeof(key_), keyLen_);
    bool tokenReady = identityReady && read(prefs, "token", token, sizeof(token), tokenLen) && tokenLen == BearerAuth::kTokenSize;
    if (tokenReady) {
      for (size_t i = 0; i < tokenLen; ++i) {
        if (!((token[i] >= '0' && token[i] <= '9') || (token[i] >= 'a' && token[i] <= 'f'))) {
          tokenReady = identityReady = false;
          break;
        }
      }
    }
    if (!identityReady || !tokenReady) {
      identityReady = generateCertificate(prefs) && generateToken(prefs, token) && prefs.putUChar("identity", 1) == 1;
      tokenReady = identityReady;
      tokenLen = tokenReady ? BearerAuth::kTokenSize : 0;
    }
    bool ok = identityReady && tokenReady && auth_.configure(token, tokenLen);
    if (ok) {
      ok = publishScreenCredentials(token);
    }
    if (!ok) {
      auth_.clear();
      clearScreenCredentials();
    }
    wipe(token, sizeof(token));
    prefs.end();
    return ok;
  }

  static esp_err_t respond(httpd_req_t* req, const char* status, const char* text) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_sendstr(req, text);
  }

  static esp_err_t respondJson(httpd_req_t* req, const char* status, const char* json) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_sendstr(req, json);
  }

  static esp_err_t consolePage(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
                       "connect-src 'self'; base-uri 'none'; frame-ancestors 'none'");
    return httpd_resp_send(req, WebConsole::kPage, HTTPD_RESP_USE_STRLEN);
  }

  static esp_err_t certificateFile(httpd_req_t* req) {
    WifiService& self = *static_cast<WifiService*>(req->user_ctx);
    httpd_resp_set_type(req, "application/x-pem-file");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    return httpd_resp_send(req, reinterpret_cast<const char*>(self.cert_), self.certLen_);
  }

  static esp_err_t setupPage(httpd_req_t* req) {
    WifiService& self = *static_cast<WifiService*>(req->user_ctx);
    char ssid[17] = {};
    char password[33] = {};
    if (!self.copyOnboardingCredentials(ssid, password)) {
      return respond(req, "404 Not Found", "ERR SETUP CLOSED");
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; "
                       "base-uri 'none'; frame-ancestors 'none'");
    wipe(ssid, sizeof(ssid));
    wipe(password, sizeof(password));
    return httpd_resp_send(req, WifiSetupPage::kPage, HTTPD_RESP_USE_STRLEN);
  }

  static bool readSetupBody(httpd_req_t* req, char (&body)[320]) {
    if (req->content_len <= 0 || static_cast<size_t>(req->content_len) >= sizeof(body)) {
      return false;
    }
    size_t received = 0;
    const uint32_t started = millis();
    while (received < static_cast<size_t>(req->content_len)) {
      if (millis() - started >= 2000) {
        return false;
      }
      const int n = httpd_req_recv(req, body + received, req->content_len - received);
      if (n <= 0) {
        return false;
      }
      for (int i = 0; i < n; ++i) {
        if (body[received + i] == '\0') {
          return false;
        }
      }
      received += static_cast<size_t>(n);
    }
    body[received] = '\0';
    return true;
  }

  static esp_err_t setupSubmit(httpd_req_t* req) {
    WifiService& self = *static_cast<WifiService*>(req->user_ctx);
    char setupSsid[33] = {};
    char setupPassword[64] = {};
    char body[320] = {};
    char screenSsid[17] = {};
    char screenPassword[33] = {};
    if (!self.copyOnboardingCredentials(screenSsid, screenPassword)) {
      wipe(body, sizeof(body));
      return respond(req, "404 Not Found", "ERR SETUP CLOSED");
    }
    wipe(screenSsid, sizeof(screenSsid));
    wipe(screenPassword, sizeof(screenPassword));
    if (!readSetupBody(req, body) || !SetupForm::parse(body, strlen(body), setupSsid, setupPassword)) {
      wipe(body, sizeof(body));
      wipe(setupSsid, sizeof(setupSsid));
      wipe(setupPassword, sizeof(setupPassword));
      return respond(req, "400 Bad Request", "ERR SETUP");
    }
    wipe(body, sizeof(body));
    const bool queued = self.enqueueNetwork(setupSsid, setupPassword);
    wipe(setupSsid, sizeof(setupSsid));
    wipe(setupPassword, sizeof(setupPassword));
    return queued ? respond(req, "202 Accepted", "OK SAVED; connect the controller to the requested Wi-Fi network") : respond(req, "503 Service Unavailable", "ERR BUSY");
  }

  static bool authorize(httpd_req_t* req, WifiService& self) {
    if (!self.powerAllowed()) {
      respond(req, "503 Service Unavailable", "ERR USB POWER ONLY");
      return false;
    }
    char authorization[8 + BearerAuth::kTokenSize] = {};
    const size_t length = httpd_req_get_hdr_value_len(req, "Authorization");
    const bool present = length == sizeof(authorization) - 1 && httpd_req_get_hdr_value_str(req, "Authorization", authorization, sizeof(authorization)) == ESP_OK;
    const auto authorized = self.auth_.checkAuthorization(present ? authorization : nullptr, present ? length : 0, millis());
    wipe(authorization, sizeof(authorization));
    if (authorized == BearerAuth::Result::ACCEPTED) {
      return true;
    }
    httpd_resp_set_hdr(req, "Connection", "close");
    respond(req, authorized == BearerAuth::Result::LOCKED ? "429 Too Many Requests" : "401 Unauthorized", "ERR AUTH");
    return false;
  }

  static bool readBody(httpd_req_t* req, char (&input)[RemoteBridge::kCommandSize]) {
    if (req->content_len <= 0 || static_cast<size_t>(req->content_len) >= sizeof(input)) {
      return false;
    }
    size_t received = 0;
    const uint32_t started = millis();
    while (received < static_cast<size_t>(req->content_len)) {
      if (millis() - started >= 2000) {
        return false;
      }
      const int n = httpd_req_recv(req, input + received, req->content_len - received);
      if (n <= 0) {
        return false;
      }
      received += static_cast<size_t>(n);
    }
    input[received] = '\0';
    return true;
  }

  static esp_err_t dispatch(httpd_req_t* req, WifiService& self, const char* command, size_t length, bool jsonResponse) {
    uint32_t id = 0;
    const auto result = self.bridge_.submit(0, command, length, true, millis(), 500, id);
    const char* status = "400 Bad Request";
    const char* error = "ERR COMMAND";
    if (result == RemoteBridge::Result::RATE_LIMITED) {
      status = "429 Too Many Requests";
      error = "ERR RATE";
    } else if (result == RemoteBridge::Result::BUSY) {
      status = "503 Service Unavailable";
      error = "ERR BUSY";
    } else if (result != RemoteBridge::Result::OK) {
      return jsonResponse ? respondJson(req, status, "{\"ok\":false,\"error\":\"ERR COMMAND\"}") : respond(req, status, error);
    }
    char reply[RemoteBridge::kReplySize];
    const uint32_t waitStart = millis();
    while (millis() - waitStart < 500) {
      const auto taken = self.bridge_.take(0, id, reply, sizeof(reply));
      if (taken == RemoteBridge::Result::OK) {
        if (!jsonResponse) {
          return respond(req, "200 OK", reply);
        }
        char body[RemoteBridge::kReplySize + 40];
        snprintf(body, sizeof(body), "{\"ok\":%s,\"result\":\"%s\"}", strncmp(reply, "OK", 2) == 0 ? "true" : "false", reply);
        return respondJson(req, "200 OK", body);
      }
      if (taken != RemoteBridge::Result::RUNNING) {
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(5));
    }
    const auto cancelled = self.bridge_.cancel(0, id);
    const char* message = (cancelled == RemoteBridge::Result::RUNNING || cancelled == RemoteBridge::Result::COMPLETED) ? "ERR RESULT UNKNOWN" : "ERR TIMEOUT";
    return jsonResponse ? respondJson(req, "503 Service Unavailable", cancelled == RemoteBridge::Result::RUNNING || cancelled == RemoteBridge::Result::COMPLETED ? "{\"ok\":false,\"error\":\"ERR RESULT UNKNOWN\"}" : "{\"ok\":false,\"error\":\"ERR TIMEOUT\"}")
                        : respond(req, "503 Service Unavailable", message);
  }

  static esp_err_t command(httpd_req_t* req) {
    WifiService& self = *static_cast<WifiService*>(req->user_ctx);
    if (!authorize(req, self)) {
      return ESP_FAIL;
    }
    char input[RemoteBridge::kCommandSize];
    if (!readBody(req, input)) {
      return respond(req, "413 Payload Too Large", "ERR LENGTH");
    }
    return dispatch(req, self, input, strlen(input), false);
  }

  static const char* stateName(const ControllerSnapshot& value) {
    if (value.fault) {
      return "FAULT";
    }
    if (!value.enabled) {
      return "IDLE";
    }
    if (value.state == 2) {
      return "RUNNING";
    }
    return "STARTING";
  }

  static esp_err_t api(httpd_req_t* req) {
    WifiService& self = *static_cast<WifiService*>(req->user_ctx);
    if (!authorize(req, self)) {
      return ESP_FAIL;
    }
    if (req->method == HTTP_GET && !strcmp(req->uri, "/api/status")) {
      const ControllerSnapshot value = self.snapshot_.read();
      char json[320];
      char temperature[24];
      if (isfinite(value.temperature)) {
        snprintf(temperature, sizeof(temperature), "%.2f", value.temperature);
      } else {
        strcpy(temperature, "null");
      }
      snprintf(json, sizeof(json),
               "{\"state\":\"%s\",\"temperature\":%s,\"setpoint\":%.1f,"
               "\"output\":%.3f,\"faults\":%u,\"remote-enabled\":%s,"
               "\"uptime\":%llu,\"time-valid\":%s,\"utc\":\"%s\"}",
               stateName(value), temperature, value.setpoint, value.output, value.fault, self.auth_.configured() ? "true" : "false", static_cast<unsigned long long>(value.uptimeMs), value.utc[0] ? "true" : "false", value.utc);
      return respondJson(req, "200 OK", json);
    }
    if (req->method != HTTP_POST) {
      return respondJson(req, "405 Method Not Allowed", "{\"ok\":false,\"error\":\"METHOD\"}");
    }

    char commandText[RemoteBridge::kCommandSize] = {};
    size_t commandLength = 0;
    if (!strcmp(req->uri, "/api/setpoint")) {
      char body[RemoteBridge::kCommandSize];
      if (!readBody(req, body)) {
        return respondJson(req, "413 Payload Too Large", "{\"ok\":false,\"error\":\"LENGTH\"}");
      }
      if (!HttpApi::setpointCommand(body, strlen(body), commandText, sizeof(commandText))) {
        return respondJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"JSON\"}");
      }
      commandLength = strlen(commandText);
    } else if (!strcmp(req->uri, "/api/start")) {
      strcpy(commandText, "START");
      commandLength = 5;
    } else if (!strcmp(req->uri, "/api/stop")) {
      strcpy(commandText, "STOP");
      commandLength = 4;
    } else if (!strcmp(req->uri, "/api/reset")) {
      strcpy(commandText, "RESET");
      commandLength = 5;
    } else {
      return respondJson(req, "404 Not Found", "{\"ok\":false,\"error\":\"NOT FOUND\"}");
    }
    return dispatch(req, self, commandText, commandLength, true);
  }

  bool startServer() {
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.servercert = cert_;
    cfg.servercert_len = certLen_ + 1;
    cfg.prvtkey_pem = key_;
    cfg.prvtkey_len = keyLen_ + 1;
    cfg.port_secure = 443;
    cfg.httpd.core_id = 1;
    cfg.httpd.task_priority = 1;
    cfg.httpd.max_open_sockets = 4;
    cfg.httpd.backlog_conn = 1;
    cfg.httpd.lru_purge_enable = true;
    cfg.httpd.max_req_hdr_len = 512;
    cfg.httpd.max_uri_len = 128;
    cfg.httpd.max_uri_handlers = 7;
    cfg.httpd.recv_wait_timeout = 1;
    cfg.httpd.send_wait_timeout = 1;
    cfg.tls_handshake_timeout_ms = 3000;
    if (httpd_ssl_start(&server_, &cfg) != ESP_OK) {
      return false;
    }

    const struct {
      const char* path;
      httpd_method_t method;
      esp_err_t (*handler)(httpd_req_t*);
    } routes[] = {
        {"/", HTTP_GET, consolePage}, {"/command", HTTP_POST, command}, {"/api/status", HTTP_GET, api}, {"/api/setpoint", HTTP_POST, api}, {"/api/start", HTTP_POST, api}, {"/api/stop", HTTP_POST, api}, {"/api/reset", HTTP_POST, api},
    };

    bool registered = true;
    for (const auto& route: routes) {
      httpd_uri_t uri = {};
      uri.uri = route.path;
      uri.method = route.method;
      uri.handler = route.handler;
      uri.user_ctx = this;
      if (httpd_register_uri_handler(server_, &uri) != ESP_OK) {
        registered = false;
        break;
      }
    }
    if (!registered) {
      if (httpd_ssl_stop(server_) != ESP_OK) {
        Serial.println("ERROR: HTTPS cleanup failed");
        return false;
      }
      server_ = nullptr;
      return false;
    }

    httpd_config_t bootstrap = HTTPD_DEFAULT_CONFIG();
    bootstrap.server_port = 80;
    bootstrap.ctrl_port = 32770;
    bootstrap.core_id = 1;
    bootstrap.task_priority = 1;
    bootstrap.max_open_sockets = 1;
    bootstrap.backlog_conn = 1;
    bootstrap.lru_purge_enable = true;
    bootstrap.max_req_hdr_len = 512;
    bootstrap.max_uri_len = 128;
    bootstrap.max_uri_handlers = 1;
    bootstrap.recv_wait_timeout = 1;
    bootstrap.send_wait_timeout = 1;
    if (httpd_start(&bootstrapServer_, &bootstrap) == ESP_OK) {
      httpd_uri_t certUri = {};
      certUri.uri = "/.well-known/server-cert.pem";
      certUri.method = HTTP_GET;
      certUri.handler = certificateFile;
      certUri.user_ctx = this;
      if (httpd_register_uri_handler(bootstrapServer_, &certUri) == ESP_OK) {
        return true;
      }
      if (httpd_stop(bootstrapServer_) != ESP_OK) {
        Serial.println("ERROR: certificate server cleanup failed");
      } else {
        bootstrapServer_ = nullptr;
      }
    }
    if (httpd_ssl_stop(server_) != ESP_OK) {
      Serial.println("ERROR: HTTPS cleanup failed");
      return false;
    }
    server_ = nullptr;
    return false;
  }

  bool stopServer() {
    if (server_) {
      if (httpd_ssl_stop(server_) != ESP_OK) {
        Serial.println("ERROR: HTTPS stop failed");
        return false;
      }
      server_ = nullptr;
    }
    if (bootstrapServer_) {
      if (httpd_stop(bootstrapServer_) != ESP_OK) {
        Serial.println("ERROR: certificate server stop failed");
        return false;
      }
      bootstrapServer_ = nullptr;
    }
    if (onboardingServer_) {
      if (httpd_stop(onboardingServer_) != ESP_OK) {
        Serial.println("ERROR: onboarding server stop failed");
        return false;
      }
      onboardingServer_ = nullptr;
      clearOnboardingCredentials();
    }
    return true;
  }

  void stopMdns() {
    if (!mdnsStarted_) {
      return;
    }
    MDNS.end();
    mdnsStarted_ = false;
  }

  bool processJob(const Job& job) {
    char setupSsid[33] = {};
    char setupPassword[64] = {};
    if (job.kind == JobKind::SETUP) {
      portENTER_CRITICAL(&jobLock_);
      memcpy(setupSsid, queuedSsid_, sizeof(setupSsid));
      memcpy(setupPassword, queuedPassword_, sizeof(setupPassword));
      wipe(queuedSsid_, sizeof(queuedSsid_));
      wipe(queuedPassword_, sizeof(queuedPassword_));
      portEXIT_CRITICAL(&jobLock_);
    }
    if (!stopServer()) {
      if (job.frame) {
        job.frame->clear();
      }
      wipe(setupSsid, sizeof(setupSsid));
      wipe(setupPassword, sizeof(setupPassword));
      return false;
    }
    if (wifiInitialized_) {
      stopMdns();
      WiFi.disconnect(true, true);
      WiFi.mode(WIFI_OFF);
    }
    wipeCredentials();
    Preferences prefs;
    if (job.kind == JobKind::PROVISION) {
      return ProvisionStore::save(prefs, *job.frame);
    }
    if (job.kind == JobKind::ERASE) {
      return ProvisionStore::erase(prefs);
    }
    if (!prefs.begin("chamber-net", false)) {
      wipe(setupSsid, sizeof(setupSsid));
      wipe(setupPassword, sizeof(setupPassword));
      return false;
    }
    prefs.remove("ssid");
    prefs.remove("password");
    const size_t ssidLength = strlen(setupSsid);
    const size_t passwordLength = strlen(setupPassword);
    const bool saved = prefs.putBytes("ssid", setupSsid, ssidLength) == ssidLength && prefs.putBytes("password", setupPassword, passwordLength) == passwordLength;
    if (!saved) {
      prefs.remove("ssid");
      prefs.remove("password");
    }
    prefs.end();
    wipe(setupSsid, sizeof(setupSsid));
    wipe(setupPassword, sizeof(setupPassword));
    return saved;
  }

  bool startOnboarding() {
    if (onboardingServer_) {
      char ssid[17] = {};
      char password[33] = {};
      const bool active = copyOnboardingCredentials(ssid, password);
      wipe(ssid, sizeof(ssid));
      wipe(password, sizeof(password));
      if (active) {
        return true;
      }
      if (!stopServer()) {
        return false;
      }
    }
    if (!powerAllowed()) {
      return false;
    }
    if (!wifiInitialized_) {
      if (!Network.begin()) {
        Serial.println("ERROR: network initialization failed");
        return false;
      }
      const esp_err_t error = RadioPlacement::initWifi();
      if (error != ESP_OK) {
        Serial.printf("ERROR: Wi-Fi initialization failed: %d\n", (int)error);
        return false;
      }
      wifiInitialized_ = true;
      RadioPlacement::reportTask("Wi-Fi", "wifi");
    }
    uint8_t random[19] = {};
    static constexpr char hex[] = "0123456789ABCDEF";
    esp_fill_random(random, sizeof(random));
    memcpy(setupSsid_, "Chamber-", 8);
    for (size_t i = 0; i < 3; ++i) {
      setupSsid_[8 + 2 * i] = hex[random[i] >> 4];
      setupSsid_[9 + 2 * i] = hex[random[i] & 0x0f];
    }
    setupSsid_[14] = '\0';
    for (size_t i = 0; i < 16; ++i) {
      setupPassword_[2 * i] = hex[random[3 + i] >> 4];
      setupPassword_[2 * i + 1] = hex[random[3 + i] & 0x0f];
    }
    setupPassword_[32] = '\0';
    wipe(random, sizeof(random));
    if (!WiFi.mode(WIFI_AP) || !WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0)) || !WiFi.softAP(setupSsid_, setupPassword_, 1, false, 1)) {
      clearOnboardingCredentials();
      WiFi.mode(WIFI_OFF);
      Serial.println("ERROR: Wi-Fi setup AP failed");
      return false;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.ctrl_port = 32771;
    config.core_id = 1;
    config.task_priority = 1;
    config.max_open_sockets = 1;
    config.backlog_conn = 1;
    config.lru_purge_enable = true;
    config.max_req_hdr_len = 512;
    config.max_uri_len = 128;
    config.max_uri_handlers = 2;
    config.recv_wait_timeout = 1;
    config.send_wait_timeout = 1;
    if (httpd_start(&onboardingServer_, &config) != ESP_OK) {
      WiFi.softAPdisconnect(true);
      clearOnboardingCredentials();
      WiFi.mode(WIFI_OFF);
      Serial.println("ERROR: Wi-Fi setup server failed");
      return false;
    }

    const struct {
      const char* path;
      httpd_method_t method;
      esp_err_t (*handler)(httpd_req_t*);
    } routes[] = {
        {"/", HTTP_GET, setupPage},
        {"/setup", HTTP_POST, setupSubmit},
    };

    for (const auto& route: routes) {
      httpd_uri_t uri = {};
      uri.uri = route.path;
      uri.method = route.method;
      uri.handler = route.handler;
      uri.user_ctx = this;
      if (httpd_register_uri_handler(onboardingServer_, &uri) != ESP_OK) {
        if (httpd_stop(onboardingServer_) != ESP_OK) {
          Serial.println("ERROR: Wi-Fi setup server cleanup failed");
          clearOnboardingCredentials();
          return false;
        }
        onboardingServer_ = nullptr;
        WiFi.softAPdisconnect(true);
        clearOnboardingCredentials();
        WiFi.mode(WIFI_OFF);
        Serial.println("ERROR: Wi-Fi setup routes failed");
        return false;
      }
    }
    portENTER_CRITICAL(&displayLock_);
    setupActive_ = true;
    portEXIT_CRITICAL(&displayLock_);
    return true;
  }

  bool startNetwork(bool& retryable) {
    retryable = true;
    if (!powerAllowed()) {
      retryable = false;
      return false;
    }
    if (!loadCredentials()) {
      wipeCredentials();
      Serial.println("WARN: Wi-Fi configuration incomplete; starting local setup");
      retryable = !startOnboarding();
      return false;
    }
    if (!wifiInitialized_) {
      if (!Network.begin()) {
        Serial.println("ERROR: network initialization failed");
        wipeCredentials();
        return false;
      }
      const esp_err_t initError = RadioPlacement::initWifi();
      if (initError != ESP_OK) {
        Serial.printf("ERROR: Wi-Fi initialization failed: %d\n", (int)initError);
        wipeCredentials();
        return false;
      }
      wifiInitialized_ = true;
    }
    if (!WiFi.mode(WIFI_STA)) {
      Serial.println("ERROR: Wi-Fi mode failed");
      wipeCredentials();
      return false;
    }
    WiFi.setHostname("chamber-heater");
    RadioPlacement::reportTask("Wi-Fi", "wifi");
    WiFi.begin(ssid_, password_);
    wipe(ssid_, sizeof(ssid_));
    wipe(password_, sizeof(password_));
    const uint32_t started = millis();
    while (powerAllowed() && WiFi.status() != WL_CONNECTED && millis() - started < 30000) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!powerAllowed()) {
      stopMdns();
      WiFi.disconnect(true, true);
      WiFi.mode(WIFI_OFF);
      return false;
    }
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("ERROR: Wi-Fi connection failed; starting local setup");
      WiFi.disconnect(true, true);
      wipeCredentials();
      retryable = !startOnboarding();
      return false;
    }
    if (!MDNS.begin("chamber-heater")) {
      Serial.println("ERROR: mDNS startup failed");
      retryable = false;
      return false;
    }
    mdnsStarted_ = true;
    MDNS.addService("http", "tcp", 80);
    MDNS.addService("https", "tcp", 443);
    if (!startServer()) {
      Serial.println("ERROR: HTTPS startup failed");
      stopMdns();
      return false;
    }
    return true;
  }

  static void taskEntry(void* arg) {
    static_cast<WifiService*>(arg)->run();
  }

  void run() {
    WiFi.persistent(false);
    bool attemptStart = true;
    bool wasAllowed = true;
    bool radioStopped = false;
    uint32_t lastFailure = millis() - 5000;
    for (;;) {
      const bool allowed = powerAllowed();
      if (allowed != wasAllowed) {
        wasAllowed = allowed;
        if (allowed) {
          attemptStart = true;
          lastFailure = millis() - 5000;
          radioStopped = false;
        }
      }
      if (!allowed) {
        if ((server_ || bootstrapServer_ || onboardingServer_) && !stopServer()) {
          vTaskDelay(pdMS_TO_TICKS(1000));
          continue;
        }
        if (!radioStopped) {
          if (wifiInitialized_) {
            stopMdns();
            WiFi.disconnect(true, true);
            WiFi.mode(WIFI_OFF);
          }
          radioStopped = true;
        }
        Job job;
        if (xQueueReceive(jobs_, &job, pdMS_TO_TICKS(100)) == pdTRUE) {
          const bool success = processJob(job);
          if (xQueueSend(results_, &success, 0) != pdTRUE) {
            Serial.println("ERROR: Wi-Fi provisioning result lost");
          }
        }
        attemptStart = false;
        continue;
      }
      radioStopped = false;
      Job job;
      if (xQueueReceive(jobs_, &job, pdMS_TO_TICKS(100)) == pdTRUE) {
        const bool success = processJob(job);
        if (!server_) {
          attemptStart = true;
          lastFailure = millis() - 5000;
        }
        if (xQueueSend(results_, &success, 0) != pdTRUE) {
          Serial.println("ERROR: Wi-Fi provisioning result lost");
        }
      }
      if ((server_ || bootstrapServer_) && WiFi.status() != WL_CONNECTED) {
        Serial.println("ERROR: Wi-Fi connection lost");
        if (stopServer()) {
          stopMdns();
          WiFi.disconnect(true, true);
          wipeCredentials();
          attemptStart = true;
          lastFailure = millis();
        } else {
          vTaskDelay(pdMS_TO_TICKS(1000));
        }
      }
      if (!server_ && attemptStart && millis() - lastFailure >= 5000) {
        attemptStart = false;
        bool retryable = false;
        if (!startNetwork(retryable)) {
          lastFailure = millis();
          attemptStart = retryable;
        }
      }
    }
  }
};
