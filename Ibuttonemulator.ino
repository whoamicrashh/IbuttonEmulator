#include "OneWireHub.h"
#include "DS2401.h"
#include <ESP8266WiFi.h>
#include <ESPAsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <stdarg.h>

const char* ap_ssid = "ibutton";
const char* ap_password = "ibutton52";

#define iButtonPort 2
#define buttonPin 5

#define BRUTE_KEY_DURATION_MS 1500

AsyncWebServer server(80);

const int KEY_MAX = 64;
int keyCount = 0;
byte keys[KEY_MAX][8];
String keyNames[KEY_MAX];

int currentKeyIndex = 0;
int universalCursor = 0;
bool keyChanged = false;

byte pendingKey[8] = {0};
bool hasPendingKey = false;
bool readMode = false;

bool bruteMode = false;
int bruteIndex = 0;
unsigned long bruteStartTime = 0;

DS2401* ds1990A = nullptr;
auto hub = OneWireHub(iButtonPort);

const int LOG_LINES = 64;
const int LOG_LINE_LEN = 96;
char logBuf[LOG_LINES][LOG_LINE_LEN];
int logCount = 0;
int logStart = 0;

void logLine(const char* fmt, ...) {
  int writeIdx;
  if (logCount < LOG_LINES) {
    writeIdx = (logStart + logCount) % LOG_LINES;
    logCount++;
  } else {
    writeIdx = logStart;
    logStart = (logStart + 1) % LOG_LINES;
  }
  va_list args;
  va_start(args, fmt);
  vsnprintf(logBuf[writeIdx], LOG_LINE_LEN, fmt, args);
  va_end(args);
  Serial.println(logBuf[writeIdx]);
}

String getLogs() {
  String result;
  for (int i = 0; i < logCount; i++) {
    int idx = (logStart + i) % LOG_LINES;
    result += String(logBuf[idx]) + "\n";
  }
  return result;
}

const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>iButton Emulator</title>
  <style>
    body { font-family: Arial, sans-serif; margin: 0 auto; padding: 16px; max-width: 720px; }
    h1 { font-size: 1.4em; margin: 0 0 12px 0; }
    h2 { font-size: 1.1em; margin: 20px 0 8px 0; }
    .current { background: #e8f5e9; padding: 10px; border: 1px solid #c8e6c9; margin-bottom: 12px; }
    .alert { background: #fff9c4; padding: 10px; border: 1px solid #fbc02d; margin-bottom: 12px; }
    .key { border: 1px solid #ddd; padding: 8px; margin: 6px 0; }
    .key.active { background: #4CAF50; color: white; }
    .name { font-weight: bold; }
    .id { font-family: monospace; font-size: 0.85em; margin-top: 4px; }
    .btn { padding: 6px 10px; margin-left: 4px; cursor: pointer; }
    button:disabled { opacity: 0.4; cursor: not-allowed; }
    .controls { margin: 12px 0; }
    .controls .btn { margin-left: 0; margin-right: 4px; }
    .own { margin: 0 0 12px 0; }
    .own .btn { margin-left: 4px; }
    .input { padding: 6px 8px; font-family: monospace; font-size: 0.9em; width: 250px; max-width: 65%; border: 1px solid #ccc; }
    .status { margin: 0 0 12px 0; padding: 8px 10px; display: none; }
    .status.ok { display: block; background: #e8f5e9; border: 1px solid #c8e6c9; }
    .status.err { display: block; background: #ffebee; border: 1px solid #ef9a9a; }
    .empty { color: #666; padding: 10px; border: 1px dashed #ddd; }
    .footer { text-align: center; margin-top: 24px; }
    .footer a { font-size: 0.85em; color: #666; text-decoration: none; }
  </style>
</head>
<body>
  <h1>iButton Emulator</h1>

  <div class="controls">
    <button class="btn" id="readBtn" onclick="startRead()">Read key</button>
    <button class="btn" id="bruteBtn" onclick="startBrute()">Brute</button>
    <button class="btn" id="univBtn" onclick="getUniversal()">Get universal key</button>
  </div>

  <div class="own">
    <input class="input" id="ownKey" placeholder="Own key hex (6 or 8 bytes)" maxlength="64" onkeydown="if(event.key==='Enter')addOwn()">
    <button class="btn" id="ownBtn" onclick="addOwn()">Add own key</button>
  </div>

  <div id="status" class="status"></div>

  <div id="readBox" class="alert" style="display:none">
    <b>Reading...</b> Apply a key to the probe now.
    <button class="btn" onclick="cancelRead()">Cancel</button>
  </div>

  <div id="bruteBox" class="alert" style="display:none">
    <b>Bruting</b> key <span id="brutePos">0/0</span> - <span id="bruteName"></span>
    <button class="btn" onclick="stopBrute()">Stop</button>
  </div>

  <div id="pendingBox" class="alert" style="display:none">
    <b>Key read:</b> <span id="pendingId" class="id"></span>
    <br>
    <button class="btn" onclick="addPending()">Add to list</button>
    <button class="btn" onclick="discardPending()">Discard</button>
  </div>

  <div id="current" class="current">
    <div><b>Current key:</b> <span id="curName">...</span></div>
    <div id="curId" class="id">...</div>
  </div>

  <h2>Keys (<span id="cnt">0</span>)</h2>
  <div id="list"></div>

  <div class="footer">
    <a href="/log">Logs</a>
  </div>

  <script>
    function load() {
      fetch('/current').then(function(r) { return r.json(); }).then(function(d) {
        document.getElementById('curName').textContent = d.name;
        document.getElementById('curId').textContent = d.key;
        document.getElementById('cnt').textContent = d.allKeys.length;

        var rb = document.getElementById('readBtn');
        var bb = document.getElementById('bruteBtn');
        var ub = document.getElementById('univBtn');
        var ob = document.getElementById('ownBtn');
        var oi = document.getElementById('ownKey');
        var rbox = document.getElementById('readBox');
        var bbox = document.getElementById('bruteBox');
        var pbox = document.getElementById('pendingBox');

        if (d.readMode) {
          rbox.style.display = 'block';
          bbox.style.display = 'none';
          pbox.style.display = 'none';
          rb.disabled = true;
          bb.disabled = true;
        } else if (d.bruteMode) {
          rbox.style.display = 'none';
          bbox.style.display = 'block';
          pbox.style.display = 'none';
          rb.disabled = true;
          bb.disabled = true;
          document.getElementById('brutePos').textContent = (d.bruteIndex + 1) + '/' + d.bruteTotal;
          document.getElementById('bruteName').textContent = d.allKeys.length ? d.allKeys[d.bruteIndex].name : '';
        } else if (d.hasPendingKey) {
          rbox.style.display = 'none';
          bbox.style.display = 'none';
          pbox.style.display = 'block';
          rb.disabled = false;
          bb.disabled = false;
          document.getElementById('pendingId').textContent = d.pendingKey;
        } else {
          rbox.style.display = 'none';
          bbox.style.display = 'none';
          pbox.style.display = 'none';
          rb.disabled = false;
          bb.disabled = false;
        }

        var busy = d.readMode || d.bruteMode;
        ub.disabled = busy;
        ob.disabled = busy;
        oi.disabled = busy;

        var html = '';
        if (d.allKeys.length === 0) {
          html = '<div class="empty">No keys yet. Use Read key, Get universal key, or add an own key.</div>';
        }
        var dis = busy ? ' disabled' : '';
        for (var i = 0; i < d.allKeys.length; i++) {
          var cls = (i === d.index) ? 'key active' : 'key';
          html += '<div class="' + cls + '">' +
                  '<span class="name">' + d.allKeys[i].name + '</span>' +
                  '<button class="btn" onclick="setKey(' + i + ')"' + dis + '>Select</button>' +
                  '<div class="id">' + d.allKeys[i].value + '</div>' +
                  '</div>';
        }
        document.getElementById('list').innerHTML = html;
      }).catch(function(e) { console.error(e); });
    }
    function showStatus(ok, text) {
      var el = document.getElementById('status');
      el.className = ok ? 'status ok' : 'status err';
      el.textContent = text;
    }
    function api(url) {
      return fetch(url).then(function(r) {
        return r.text().then(function(t) {
          if (!r.ok) {
            showStatus(false, t || ('HTTP ' + r.status));
            return null;
          }
          showStatus(true, t);
          return t;
        });
      }).then(function(t) {
        load();
        return t;
      }).catch(function(e) { showStatus(false, String(e)); });
    }
    function startRead() { api('/readkey'); }
    function cancelRead() { fetch('/cancelread').then(load); }
    function startBrute() { api('/startbrute'); }
    function stopBrute() { fetch('/stopbrute').then(load); }
    function getUniversal() { api('/getuniversal'); }
    function addOwn() {
      var input = document.getElementById('ownKey');
      var v = input.value.trim();
      if (!v) { showStatus(false, 'Enter key hex first'); return; }
      api('/addkey?data=' + encodeURIComponent(v)).then(function(t) {
        if (t) input.value = '';
      });
    }
    function setKey(i) { fetch('/setkey?idx=' + i).then(load); }
    function addPending() { fetch('/addpending').then(load); }
    function discardPending() { fetch('/discardpending').then(load); }
    setInterval(load, 500);
    window.onload = load;
  </script>
</body>
</html>
)rawliteral";

const char log_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>iButton Logs</title>
  <style>
    body { font-family: monospace; padding: 16px; max-width: 900px; margin: 0 auto; }
    h1 { font-size: 1.2em; }
    pre { background: #f4f4f4; padding: 10px; border: 1px solid #ddd; white-space: pre-wrap; word-wrap: break-word; }
    a { display: inline-block; margin-bottom: 12px; font-family: Arial, sans-serif; }
  </style>
</head>
<body>
  <a href="/">&laquo; Back</a>
  <h1>Logs</h1>
  <pre id="logs">loading...</pre>
  <script>
    function loadLogs() {
      fetch('/logdata').then(function(r) { return r.text(); }).then(function(t) {
        document.getElementById('logs').textContent = t;
      }).catch(function(e) { console.error(e); });
    }
    setInterval(loadLogs, 1500);
    window.onload = loadLogs;
  </script>
</body>
</html>
)rawliteral";

String keyToString(byte* key) {
  String s;
  for (int i = 0; i < 8; i++) {
    if (key[i] < 0x10) s += "0";
    s += String(key[i], HEX);
    if (i < 7) s += ":";
  }
  return s;
}

byte calcCRC8(const byte *data, byte len) {
  byte crc = 0;
  for (byte i = 0; i < len; i++) {
    byte inbyte = data[i];
    for (byte j = 0; j < 8; j++) {
      byte mix = (crc ^ inbyte) & 0x01;
      crc >>= 1;
      if (mix) crc ^= 0x8C;
      inbyte >>= 1;
    }
  }
  return crc;
}

struct UniversalTemplate {
  byte rom[7];
  const char* name;
};

const int UNIVERSAL_COUNT = 20;
const UniversalTemplate universalTemplates[UNIVERSAL_COUNT] = {
  {{0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, "Standard universal"},
  {{0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00}, "UK-1 Metakom 2003"},
  {{0x01, 0xBE, 0x40, 0x11, 0x5A, 0x36, 0x00}, "UK-2 Vizit 99%"},
  {{0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, "UK-3 Cyfral"},
  {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00}, "Metakom 95%"},
  {{0x01, 0x71, 0xA8, 0x75, 0x0F, 0x00, 0x00}, "Vizit 55%"},
  {{0x0F, 0xBE, 0x40, 0x11, 0x5A, 0x36, 0x00}, "Vizit 50% (0F BE)"},
  {{0x11, 0xBE, 0x40, 0x11, 0x5B, 0x00, 0x00}, "Vizit 50% (11 BE)"},
  {{0x01, 0xBE, 0x40, 0x11, 0x5A, 0x56, 0x00}, "Vizit 56%"},
  {{0x01, 0xBE, 0x40, 0x11, 0x00, 0x00, 0x00}, "Vizit 00%"},
  {{0x01, 0xA9, 0xE4, 0x3C, 0x09, 0x00, 0x00}, "Eltis up to 90%"},
  {{0x01, 0xFF, 0xFF, 0x01, 0x00, 0x00, 0x00}, "Cyfral + filter"},
  {{0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0xFF}, "Universal 1F"},
  {{0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x2F, 0xFF}, "Universal 2F"},
  {{0x01, 0x53, 0xD4, 0xFE, 0x00, 0x00, 0x7E}, "Cyfral/Metakom 53D4"},
  {{0x01, 0x53, 0xD4, 0xFE, 0x00, 0x00, 0x00}, "Vizit 99% (53D4)"},
  {{0x01, 0x00, 0x00, 0x00, 0x00, 0x90, 0x19}, "Old intercoms (90 19)"},
  {{0x01, 0x00, 0xBE, 0x11, 0xAA, 0x00, 0x00}, "KeyMan"},
  {{0x01, 0x76, 0xB8, 0x2E, 0x0F, 0x00, 0x00}, "Forward"},
  {{0x01, 0xC9, 0x9F, 0x4D, 0x01, 0x00, 0x00}, "Komfort"}
};

int findKey(const byte* rom) {
  for (int i = 0; i < keyCount; i++) {
    if (memcmp(keys[i], rom, 8) == 0) return i;
  }
  return -1;
}

bool addNextUniversalKey(int& outIndex, bool& addedNew) {
  for (int attempt = 0; attempt < UNIVERSAL_COUNT; attempt++) {
    int t = universalCursor % UNIVERSAL_COUNT;
    universalCursor = (universalCursor + 1) % UNIVERSAL_COUNT;

    byte rom[8];
    memcpy(rom, universalTemplates[t].rom, 7);
    rom[7] = calcCRC8(rom, 7);

    int existing = findKey(rom);
    if (existing >= 0) {
      outIndex = existing;
      addedNew = false;
      return true;
    }
    if (keyCount >= KEY_MAX) return false;

    memcpy(keys[keyCount], rom, 8);
    keyNames[keyCount] = String(universalTemplates[t].name);
    outIndex = keyCount;
    keyCount++;
    addedNew = true;
    return true;
  }
  return false;
}

int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool parseOwnKey(const String& input, byte out[8]) {
  byte raw[8];
  int n = 0;
  int hi = -1;
  for (unsigned int i = 0; i < input.length(); i++) {
    char c = input.charAt(i);
    if (c == ':' || c == '-' || c == '_' || c == '.' || c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
    int nib = hexNibble(c);
    if (nib < 0) return false;
    if (hi < 0) {
      hi = nib;
    } else {
      if (n >= 8) return false;
      raw[n++] = (byte)((hi << 4) | nib);
      hi = -1;
    }
  }
  if (hi >= 0) return false;

  if (n == 6) {
    out[0] = 0x01;
    memcpy(out + 1, raw, 6);
  } else if (n == 7) {
    if (raw[0] != 0x01) return false;
    memcpy(out, raw, 7);
  } else if (n == 8) {
    if (raw[0] != 0x01) return false;
    memcpy(out, raw, 7);
  } else {
    return false;
  }
  out[7] = calcCRC8(out, 7);
  return true;
}

void rebuildDs1990() {
  if (ds1990A != nullptr) {
    hub.detach(*ds1990A);
    delete ds1990A;
    ds1990A = nullptr;
  }
  if (keyCount == 0) return;
  if (currentKeyIndex < 0 || currentKeyIndex >= keyCount) currentKeyIndex = 0;
  ds1990A = new DS2401(
    keys[currentKeyIndex][0], keys[currentKeyIndex][1], keys[currentKeyIndex][2],
    keys[currentKeyIndex][3], keys[currentKeyIndex][4], keys[currentKeyIndex][5],
    keys[currentKeyIndex][6]
  );
  hub.attach(*ds1990A);
}

static inline void owRelease() {
  pinMode(iButtonPort, INPUT_PULLUP);
}

static inline void owLow() {
  digitalWrite(iButtonPort, LOW);
  pinMode(iButtonPort, OUTPUT);
}

static bool owReset() {
  noInterrupts();
  owLow();
  delayMicroseconds(480);
  owRelease();
  delayMicroseconds(70);
  bool presence = (digitalRead(iButtonPort) == LOW);
  delayMicroseconds(410);
  interrupts();
  return presence;
}

static void owWriteBit(uint8_t v) {
  noInterrupts();
  if (v) {
    owLow();
    delayMicroseconds(6);
    owRelease();
    delayMicroseconds(64);
  } else {
    owLow();
    delayMicroseconds(60);
    owRelease();
    delayMicroseconds(10);
  }
  interrupts();
}

static uint8_t owReadBit() {
  noInterrupts();
  owLow();
  delayMicroseconds(6);
  owRelease();
  delayMicroseconds(9);
  uint8_t v = (digitalRead(iButtonPort) == HIGH) ? 1 : 0;
  delayMicroseconds(55);
  interrupts();
  return v;
}

static void owWriteByte(uint8_t b) {
  for (uint8_t i = 0; i < 8; i++) {
    owWriteBit(b & 1);
    b >>= 1;
  }
}

static uint8_t owReadByte() {
  uint8_t b = 0;
  for (uint8_t i = 0; i < 8; i++) {
    b >>= 1;
    if (owReadBit()) b |= 0x80;
  }
  return b;
}

bool tryReadKey() {
  if (!owReset()) {
    return false;
  }
  owWriteByte(0x33);
  byte rom[8];
  for (int i = 0; i < 8; i++) {
    rom[i] = owReadByte();
  }
  if (rom[0] != 0x01) {
    logLine("[ibutton] wrong family: %02X", rom[0]);
    return false;
  }
  if (calcCRC8(rom, 7) != rom[7]) {
    logLine("[ibutton] CRC fail");
    return false;
  }
  memcpy(pendingKey, rom, 8);
  hasPendingKey = true;
  logLine("[ibutton] read ok: %s", keyToString(pendingKey).c_str());
  return true;
}

void startReadMode() {
  if (readMode) return;
  readMode = true;
  hasPendingKey = false;
  if (ds1990A != nullptr) hub.detach(*ds1990A);
  pinMode(iButtonPort, INPUT_PULLUP);
  logLine("[ibutton] read mode ON, waiting for key");
}

void endReadMode() {
  if (!readMode) return;
  readMode = false;
  pinMode(iButtonPort, INPUT_PULLUP);
  keyChanged = true;
  logLine("[ibutton] read mode OFF, emulation resumes");
}

bool startBruteMode() {
  if (bruteMode || keyCount == 0) return false;
  bruteMode = true;
  bruteIndex = 0;
  currentKeyIndex = 0;
  keyChanged = true;
  bruteStartTime = millis();
  logLine("[ibutton] brute started");
  return true;
}

void stopBruteMode() {
  if (!bruteMode) return;
  bruteMode = false;
  logLine("[ibutton] brute stopped at key %d", bruteIndex);
}

String buildCurrentJson() {
  String j;
  j += "{";
  if (keyCount > 0) {
    j += "\"index\":" + String(currentKeyIndex) + ",";
    j += "\"name\":\"" + String(keyNames[currentKeyIndex]) + "\",";
    j += "\"key\":\"" + keyToString(keys[currentKeyIndex]) + "\",";
  } else {
    j += "\"index\":-1,";
    j += "\"name\":\"No keys\",";
    j += "\"key\":\"--\",";
  }
  j += "\"readMode\":" + String(readMode ? "true" : "false") + ",";
  j += "\"bruteMode\":" + String(bruteMode ? "true" : "false") + ",";
  j += "\"bruteIndex\":" + String(bruteIndex) + ",";
  j += "\"bruteTotal\":" + String(keyCount) + ",";
  j += "\"hasPendingKey\":" + String(hasPendingKey ? "true" : "false") + ",";
  if (hasPendingKey) {
    j += "\"pendingKey\":\"" + keyToString(pendingKey) + "\",";
  } else {
    j += "\"pendingKey\":\"\",";
  }
  j += "\"allKeys\":[";
  for (int i = 0; i < keyCount; i++) {
    j += "{\"name\":\"" + String(keyNames[i]) + "\",";
    j += "\"value\":\"" + keyToString(keys[i]) + "\"}";
    if (i < keyCount - 1) j += ",";
  }
  j += "]}";
  return j;
}

void setup() {
  Serial.begin(115200);
  while (!Serial) delay(10);

  logLine("[ibutton] boot");

  pinMode(buttonPin, INPUT_PULLUP);

  WiFi.persistent(false);
  WiFi.disconnect(true);
  delay(200);
  WiFi.mode(WIFI_AP);
  bool ap_ok = WiFi.softAP(ap_ssid, ap_password);
  IPAddress ap_ip = WiFi.softAPIP();
  String ap_ip_str = ap_ok ? ap_ip.toString() : String("N/A");
  logLine("[ibutton] AP %s, IP %s", ap_ok ? "ok" : "fail", ap_ip_str.c_str());

  logLine("[ibutton] key list empty, add own or universal keys via web");

  rebuildDs1990();

  server.on("/", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(200, "text/html", String(index_html));
  });

  server.on("/log", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(200, "text/html", String(log_html));
  });

  server.on("/logdata", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(200, "text/plain", getLogs());
  });

  server.on("/current", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(200, "application/json", buildCurrentJson());
  });

  server.on("/setkey", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (readMode) { req->send(403, "text/plain", "Read mode is on"); return; }
    if (bruteMode) { req->send(403, "text/plain", "Brute mode is on"); return; }
    if (!req->hasParam("idx")) { req->send(400, "text/plain", "missing idx"); return; }
    int newIdx = req->getParam("idx")->value().toInt();
    if (newIdx < 0 || newIdx >= keyCount) { req->send(400, "text/plain", "invalid idx"); return; }
    currentKeyIndex = newIdx;
    keyChanged = true;
    req->send(200, "text/plain", "ok");
    logLine("[ibutton] key %d via web", newIdx);
  });

  server.on("/readkey", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (readMode) { req->send(403, "text/plain", "Already reading"); return; }
    if (bruteMode) { req->send(403, "text/plain", "Brute mode is on"); return; }
    startReadMode();
    req->send(200, "text/plain", "read started");
  });

  server.on("/cancelread", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (readMode) endReadMode();
    req->send(200, "text/plain", "read cancelled");
  });

  server.on("/startbrute", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (readMode) { req->send(403, "text/plain", "Read mode is on"); return; }
    if (bruteMode) { req->send(403, "text/plain", "Already bruting"); return; }
    if (!startBruteMode()) { req->send(400, "text/plain", "no keys in list"); return; }
    req->send(200, "text/plain", "brute started");
  });

  server.on("/stopbrute", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (bruteMode) stopBruteMode();
    req->send(200, "text/plain", "brute stopped");
  });

  server.on("/getuniversal", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (readMode) { req->send(403, "text/plain", "Read mode is on"); return; }
    if (bruteMode) { req->send(403, "text/plain", "Brute mode is on"); return; }
    int idx = -1;
    bool addedNew = false;
    if (!addNextUniversalKey(idx, addedNew)) { req->send(400, "text/plain", "list full"); return; }
    currentKeyIndex = idx;
    keyChanged = true;
    if (addedNew) {
      logLine("[ibutton] universal key added %d: %s (%s)", idx, keyNames[idx].c_str(), keyToString(keys[idx]).c_str());
      req->send(200, "text/plain", "Added: " + keyNames[idx] + " " + keyToString(keys[idx]));
    } else {
      logLine("[ibutton] universal key already in list, selected %d", idx);
      req->send(200, "text/plain", "Selected: " + keyNames[idx] + " " + keyToString(keys[idx]));
    }
  });

  server.on("/addkey", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (readMode) { req->send(403, "text/plain", "Read mode is on"); return; }
    if (bruteMode) { req->send(403, "text/plain", "Brute mode is on"); return; }
    if (!req->hasParam("data")) { req->send(400, "text/plain", "missing data"); return; }
    byte rom[8];
    if (!parseOwnKey(req->getParam("data")->value(), rom)) {
      req->send(400, "text/plain", "bad key: enter 6 serial bytes or 8 ROM bytes in hex");
      return;
    }
    int existing = findKey(rom);
    if (existing >= 0) {
      currentKeyIndex = existing;
      keyChanged = true;
      logLine("[ibutton] own key already at %d, selected", existing);
      req->send(200, "text/plain", "Already in list: " + keyNames[existing] + " " + keyToString(keys[existing]));
      return;
    }
    if (keyCount >= KEY_MAX) { req->send(400, "text/plain", "list full"); return; }
    int idx = keyCount;
    memcpy(keys[idx], rom, 8);
    keyNames[idx] = "Own " + keyToString(rom);
    keyCount++;
    currentKeyIndex = idx;
    keyChanged = true;
    logLine("[ibutton] own key added %d: %s", idx, keyToString(keys[idx]).c_str());
    req->send(200, "text/plain", "Added: " + keyNames[idx] + " " + keyToString(keys[idx]));
  });

  server.on("/addpending", HTTP_GET, [](AsyncWebServerRequest *req) {
    if (!hasPendingKey) { req->send(400, "text/plain", "no pending key"); return; }
    int existing = findKey(pendingKey);
    if (existing >= 0) {
      currentKeyIndex = existing;
      keyChanged = true;
      hasPendingKey = false;
      logLine("[ibutton] pending key already at %d, selected", existing);
      req->send(200, "text/plain", "already in list");
      return;
    }
    if (keyCount >= KEY_MAX) { req->send(400, "text/plain", "list full"); return; }
    memcpy(keys[keyCount], pendingKey, 8);
    keyNames[keyCount] = "Custom " + keyToString(pendingKey);
    currentKeyIndex = keyCount;
    keyChanged = true;
    keyCount++;
    hasPendingKey = false;
    req->send(200, "text/plain", "added");
    logLine("[ibutton] added key %d and activated", keyCount - 1);
  });

  server.on("/discardpending", HTTP_GET, [](AsyncWebServerRequest *req) {
    hasPendingKey = false;
    req->send(200, "text/plain", "discarded");
    logLine("[ibutton] pending discarded");
  });

  server.onNotFound([](AsyncWebServerRequest *req) {
    logLine("[ibutton] 404 %s", req->url().c_str());
    req->send(404, "text/plain", "not found");
  });

  server.begin();
  logLine("[ibutton] http up");
}

void loop() {
  if (keyChanged && !readMode) {
    rebuildDs1990();
    keyChanged = false;
    if (keyCount > 0) {
      logLine("[ibutton] now key %d (%s)", currentKeyIndex, keyNames[currentKeyIndex].c_str());
    }
  }

  static bool lastBtn = HIGH;
  bool btn = digitalRead(buttonPin);
  if (!readMode && !bruteMode && keyCount > 0 && lastBtn == HIGH && btn == LOW) {
    currentKeyIndex = (currentKeyIndex + 1) % keyCount;
    keyChanged = true;
    logLine("[ibutton] button pressed");
  }
  lastBtn = btn;

  if (readMode) {
    if (tryReadKey()) {
      endReadMode();
    } else {
      delay(50);
    }
  } else if (bruteMode) {
    unsigned long now = millis();
    if (now - bruteStartTime >= BRUTE_KEY_DURATION_MS) {
      bruteIndex++;
      if (bruteIndex >= keyCount) {
        bruteMode = false;
        logLine("[ibutton] brute finished");
      } else {
        currentKeyIndex = bruteIndex;
        keyChanged = true;
        bruteStartTime = now;
        logLine("[ibutton] brute key %d/%d", bruteIndex + 1, keyCount);
      }
    }
    hub.poll();
    delay(5);
  } else {
    hub.poll();
    delay(10);
  }
}
