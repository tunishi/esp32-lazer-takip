/* =====================================================================
   LAZER HEDEF TAKIP KULESI - ESP32 (esp32dev), PC'SIZ / KAMERASIZ SURUM
   =====================================================================
   Kamera + PC yok. ESP32 kendi basina calisir:
   - HC-SR04 lazerle AYNI YONE bakacak sekilde pan/tilt uzerine monteli.
   - Pan servo 0-180 derece arasi tarar, surekli mesafe okur.
   - Mesafe esigin altina duserse: tarama durur, KILITLENIR, lazer yanar.
   - Hedef uzaklasirsa: tarama kaldigi yerden devam eder.
   Ayrica ESP32 kendi WiFi'sinde bir web sayfasi yayinlar (telefon radar
   ekrani): telefonun tarayicisindan ESP32'nin IP adresine (veya
   http://esp32-turret.local adresine) girince anlik aci/mesafe/kilit
   durumunu klasik radar tarama gorseliyle izleyebilirsin.

   ---- BAGLANTI (kucuk breadboard / kartin tek tarafi icin secildi) ----
   Pan servo  sinyal (turuncu/sari) -> D14 (GPIO14)
   Tilt servo sinyal (turuncu/sari) -> D27 (GPIO27)  (sabit acida durur)
   Lazer (KY-008) sinyal (S)        -> D26 (GPIO26)
   HC-SR04 TRIG                     -> D25 (GPIO25)
   HC-SR04 ECHO                     -> D34 (GPIO34, GIRIS-ONLY, tam bu is icin uygun)

   HC-SR04 ECHO 5V mantik seviyesinde, ESP32 pini 3.3V'a kadar dayanikli!
   ECHO ile D34 arasina VOLTAJ BOLUCU sart:
     ECHO --[1k ohm]--+--[2k ohm]-- GND
                       |
                      D34
   (1k/2k oraniyla 5V -> ~3.3V'a duser)

   Servo/lazer/HC-SR04 gucu: ayri 4xAA pil paketinden (5-6V), pil (-) ile
   ESP32 GND'si MUTLAKA ortak. ESP32'nin kendi 5V/3V3 pininden servo
   BESLEME (brownout/reset olur).

   ---- WIFI ----
   Asagidaki iki satiri kendi agina gore doldur, sonra flash'la:
   ===================================================================== */
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ESP32Servo.h>
#include <Preferences.h>
#include "wifi_secrets.h"  // WIFI_SSID / WIFI_PASS burada tanimli, git'e girmez (bkz. wifi_secrets.h.example)

// ---- Pinler ----
const int PAN_PIN   = 14;
const int TILT_PIN  = 27;
const int LASER_PIN = 26;
const int TRIG_PIN  = 25;
const int ECHO_PIN  = 34;

// ---- Tarama / kilitleme ayarlari ----
const int SCAN_MIN  = 0;
const int SCAN_MAX  = 180;
const int SCAN_STEP = 2;                    // her adimda kac derece
const unsigned long SCAN_STEP_MS   = 40;    // adimlar arasi bekleme
const unsigned long PING_INTERVAL_MS = 60;  // HC-SR04 okuma araligi
const float UNLOCK_MARGIN_CM = 20.0f;       // kilit acilirken lockDistance'a eklenen pay (histerezis)
const float MAX_RANGE_CM = 200.0f;          // radar ekraninda gosterilecek max mesafe
const int FIXED_TILT = 90;                  // tilt sabit acida durur

Servo panServo;
Servo tiltServo;
WebServer server(80);
Preferences prefs;

float lockDistanceCm = 100.0f;  // artik sabit degil, /config ile degistirilebilir + NVS'de saklanir

enum State { SCANNING, LOCKED };
State state = SCANNING;
int scanAngle = 90;
int scanDir = 1;
unsigned long lastStepTime = 0;
unsigned long lastPingTime = 0;
float lastDistance = -1;

float readDistanceCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  unsigned long duration = pulseIn(ECHO_PIN, HIGH, 25000UL);  // ~4m menzil timeout
  if (duration == 0) return -1;
  return duration * 0.0343f / 2.0f;
}

// ---- Telefon radar sayfasi ----
const char RADAR_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
<title>Lazer Takip Radar</title>
<style>
  :root { color-scheme: dark; }
  * { box-sizing: border-box; }
  body {
    margin: 0; background: #05100a; color: #8fffb0;
    font-family: 'Courier New', monospace;
    display: flex; flex-direction: column; align-items: center;
    min-height: 100vh; padding: 12px;
  }
  h1 { font-size: 14px; letter-spacing: 2px; text-transform: uppercase; color: #4dffa0; margin: 4px 0 2px; }
  .topbar { width: 100%; max-width: 480px; display: flex; justify-content: space-between;
            align-items: center; font-size: 11px; color: #4a9a70; margin-bottom: 10px; }
  .topbar span.dot { display: inline-block; width: 7px; height: 7px; border-radius: 50%;
            background: #ff5b5b; margin-right: 5px; }
  .topbar span.dot.ok { background: #4dffa0; box-shadow: 0 0 6px #4dffa0; }
  .gear { cursor: pointer; background: #0a1f14; border: 1px solid #1e4d33; border-radius: 6px;
          padding: 5px 10px; color: #4dffa0; font-size: 13px; user-select: none; }
  .wrap { position: relative; width: 100%; max-width: 480px; }
  canvas { width: 100%; display: block; }
  #fg { position: absolute; top: 0; left: 0; }
  .hud { width: 100%; max-width: 480px; display: flex; justify-content: space-between; margin-top: 12px; font-size: 13px; }
  .stat { background: #0a1f14; border: 1px solid #1e4d33; border-radius: 6px; padding: 8px 14px; flex: 1; margin: 0 4px; text-align: center; }
  .stat .label { font-size: 10px; color: #4a9a70; letter-spacing: 1px; }
  .stat .value { font-size: 18px; color: #baffd4; margin-top: 2px; }
  .locked .value { color: #ff5b5b; }
  .spark { width: 100%; max-width: 480px; height: 50px; display: block; margin-top: 10px;
           background: #0a1f14; border: 1px solid #1e4d33; border-radius: 6px; }
  .panel { width: 100%; max-width: 480px; background: #0a1f14; border: 1px solid #1e4d33;
           border-radius: 8px; padding: 16px; margin-top: 12px; display: none; }
  .panel.open { display: block; }
  .panel label { font-size: 11px; color: #4a9a70; letter-spacing: 1px; display: block; margin-bottom: 8px; }
  .panel .row { display: flex; gap: 8px; align-items: center; }
  .panel input[type=range] { flex: 1; accent-color: #4dffa0; }
  .panel input[type=number] { width: 64px; background: #05100a; border: 1px solid #1e4d33;
           color: #baffd4; border-radius: 4px; padding: 6px; font-family: inherit; }
  .panel button { margin-top: 12px; width: 100%; background: #143d26; border: 1px solid #4dffa0;
           color: #baffd4; padding: 8px; border-radius: 6px; font-family: inherit; font-size: 13px;
           cursor: pointer; }
  .panel button:active { background: #1e4d33; }
  .panel .saved { font-size: 11px; color: #4dffa0; margin-top: 6px; height: 14px; }
</style>
</head>
<body>
  <div class="topbar">
    <span><span class="dot" id="connDot"></span><span id="ipLabel">baglaniyor...</span></span>
    <span class="gear" id="gearBtn">&#9881; ayarlar</span>
  </div>
  <h1>Lazer Hedef Takip &mdash; Radar</h1>
  <div class="wrap">
    <canvas id="bg" width="480" height="260"></canvas>
    <canvas id="fg" width="480" height="260"></canvas>
  </div>
  <div class="hud">
    <div class="stat" id="statAngle"><div class="label">ACI</div><div class="value">--</div></div>
    <div class="stat" id="statDist"><div class="label">MESAFE</div><div class="value">--</div></div>
    <div class="stat" id="statMode"><div class="label">DURUM</div><div class="value">--</div></div>
  </div>
  <canvas class="spark" id="spark" width="480" height="50"></canvas>

  <div class="panel" id="panel">
    <label>KILITLENME MESAFESI: <span id="lockVal">--</span> cm</label>
    <div class="row">
      <input type="range" id="lockRange" min="10" max="200" step="1">
      <input type="number" id="lockNum" min="10" max="200" step="1">
    </div>
    <button id="saveBtn">KAYDET</button>
    <div class="saved" id="savedMsg"></div>
  </div>

<script>
const bg = document.getElementById('bg'), fg = document.getElementById('fg');
const bctx = bg.getContext('2d'), fctx = fg.getContext('2d');
const W = bg.width, H = bg.height, cx = W/2, cy = H - 8, R = Math.min(W/2, H) - 20;
let maxRange = 200;

function drawGrid() {
  bctx.clearRect(0,0,W,H);
  bctx.strokeStyle = 'rgba(77,255,160,0.35)';
  bctx.fillStyle = 'rgba(77,255,160,0.55)';
  bctx.font = '10px monospace';
  bctx.lineWidth = 1;
  for (let f = 0.25; f <= 1.0; f += 0.25) {
    bctx.beginPath();
    bctx.arc(cx, cy, R*f, Math.PI, 2*Math.PI);
    bctx.stroke();
    bctx.fillText(Math.round(maxRange*f) + 'cm', cx + R*f*Math.cos(Math.PI*0.82) - 10, cy - R*f*Math.sin(Math.PI*0.82));
  }
  [0,45,90,135,180].forEach(deg => {
    const a = deg*Math.PI/180;
    bctx.beginPath();
    bctx.moveTo(cx, cy);
    bctx.lineTo(cx + R*Math.cos(a), cy - R*Math.sin(a));
    bctx.stroke();
    bctx.fillText(deg+'°', cx + (R+8)*Math.cos(a) - 8, cy - (R+8)*Math.sin(a));
  });
  bctx.beginPath();
  bctx.arc(cx, cy, R, Math.PI, 2*Math.PI);
  bctx.strokeStyle = 'rgba(77,255,160,0.6)';
  bctx.stroke();
}
drawGrid();

function drawSweep(angleDeg, dist, locked) {
  fctx.fillStyle = 'rgba(5,16,10,0.25)';
  fctx.fillRect(0,0,W,H);

  const a = angleDeg*Math.PI/180;
  const sx = cx + R*Math.cos(a), sy = cy - R*Math.sin(a);

  const grad = fctx.createLinearGradient(cx, cy, sx, sy);
  grad.addColorStop(0, 'rgba(77,255,160,0)');
  grad.addColorStop(1, 'rgba(120,255,180,0.9)');
  fctx.strokeStyle = grad;
  fctx.lineWidth = 2;
  fctx.beginPath();
  fctx.moveTo(cx, cy);
  fctx.lineTo(sx, sy);
  fctx.stroke();

  if (locked && dist > 0) {
    const r = Math.min(dist / maxRange, 1) * R;
    const bx = cx + r*Math.cos(a), by = cy - r*Math.sin(a);
    fctx.beginPath();
    fctx.arc(bx, by, 6, 0, 2*Math.PI);
    fctx.fillStyle = '#ff4d4d';
    fctx.shadowColor = '#ff4d4d';
    fctx.shadowBlur = 12;
    fctx.fill();
    fctx.shadowBlur = 0;
  }
}

// ---- sparkline: son okumalarin gurultu mu gercek mi oldugunu gormek icin ----
const spark = document.getElementById('spark');
const sctx = spark.getContext('2d');
const SW = spark.width, SH = spark.height;
const histLen = 80;
const distHist = new Array(histLen).fill(null);

function pushHist(d) {
  distHist.shift();
  distHist.push(d > 0 ? d : null);
}

function drawSpark(lockDistance) {
  sctx.clearRect(0,0,SW,SH);
  const vals = distHist.filter(v => v !== null);
  const peak = Math.max(maxRange, ...(vals.length ? vals : [maxRange]));

  // esik cizgisi
  if (lockDistance) {
    const ly = SH - (lockDistance/peak)*SH;
    sctx.strokeStyle = 'rgba(255,91,91,0.5)';
    sctx.setLineDash([4,3]);
    sctx.beginPath();
    sctx.moveTo(0, ly); sctx.lineTo(SW, ly);
    sctx.stroke();
    sctx.setLineDash([]);
  }

  sctx.strokeStyle = '#4dffa0';
  sctx.lineWidth = 1.5;
  sctx.beginPath();
  let started = false;
  distHist.forEach((v, i) => {
    if (v === null) { started = false; return; }
    const x = (i/(histLen-1))*SW;
    const y = SH - Math.min(v/peak, 1)*SH;
    if (!started) { sctx.moveTo(x,y); started = true; }
    else sctx.lineTo(x,y);
  });
  sctx.stroke();
}

async function poll() {
  try {
    const r = await fetch('/status', {cache: 'no-store'});
    const s = await r.json();
    maxRange = s.maxRange || maxRange;
    drawSweep(s.angle, s.dist, s.locked);
    pushHist(s.dist);
    drawSpark(s.lockDistance);
    document.querySelector('#statAngle .value').textContent = s.angle + '°';
    document.querySelector('#statDist .value').textContent = s.dist > 0 ? s.dist.toFixed(0)+' cm' : '--';
    const modeEl = document.getElementById('statMode');
    modeEl.querySelector('.value').textContent = s.locked ? 'KILITLI' : 'TARANIYOR';
    modeEl.classList.toggle('locked', s.locked);
    document.getElementById('connDot').classList.add('ok');
    if (!panelDirty) {
      lockRange.value = s.lockDistance;
      lockNum.value = s.lockDistance;
      lockVal.textContent = s.lockDistance.toFixed(0);
    }
  } catch (e) {
    document.getElementById('connDot').classList.remove('ok');
  }
  setTimeout(poll, 150);
}

// ---- ust bilgi cubugu: IP / mDNS / sinyal ----
async function loadInfo() {
  try {
    const r = await fetch('/info', {cache: 'no-store'});
    const s = await r.json();
    document.getElementById('ipLabel').textContent = s.ip + '  (' + s.rssi + ' dBm)';
  } catch (e) {
    document.getElementById('ipLabel').textContent = 'baglanti yok';
  }
}
loadInfo();
setInterval(loadInfo, 5000);

// ---- ayarlar paneli ----
const panelEl = document.getElementById('panel');
const gearBtn = document.getElementById('gearBtn');
const lockRange = document.getElementById('lockRange');
const lockNum = document.getElementById('lockNum');
const lockVal = document.getElementById('lockVal');
const saveBtn = document.getElementById('saveBtn');
const savedMsg = document.getElementById('savedMsg');
let panelDirty = false;

gearBtn.addEventListener('click', () => panelEl.classList.toggle('open'));
lockRange.addEventListener('input', () => { panelDirty = true; lockNum.value = lockRange.value; lockVal.textContent = lockRange.value; });
lockNum.addEventListener('input', () => { panelDirty = true; lockRange.value = lockNum.value; lockVal.textContent = lockNum.value; });

saveBtn.addEventListener('click', async () => {
  try {
    await fetch('/config', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: 'lockDistance=' + encodeURIComponent(lockNum.value)
    });
    savedMsg.textContent = 'Kaydedildi.';
    panelDirty = false;
    setTimeout(() => savedMsg.textContent = '', 2000);
  } catch (e) {
    savedMsg.textContent = 'Kaydedilemedi, baglantiyi kontrol et.';
  }
});

poll();
</script>
</body>
</html>
)rawliteral";

void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", RADAR_HTML);
}

void handleStatus() {
  String json = "{";
  json += "\"angle\":" + String(scanAngle) + ",";
  json += "\"dist\":" + String(lastDistance, 1) + ",";
  json += "\"locked\":" + String(state == LOCKED ? "true" : "false") + ",";
  json += "\"maxRange\":" + String(MAX_RANGE_CM, 0) + ",";
  json += "\"lockDistance\":" + String(lockDistanceCm, 1);
  json += "}";
  server.send(200, "application/json", json);
}

void handleConfigGet() {
  String json = "{";
  json += "\"lockDistance\":" + String(lockDistanceCm, 1) + ",";
  json += "\"maxRange\":" + String(MAX_RANGE_CM, 0);
  json += "}";
  server.send(200, "application/json", json);
}

void handleConfigPost() {
  if (server.hasArg("lockDistance")) {
    float v = server.arg("lockDistance").toFloat();
    if (v >= 10.0f && v <= MAX_RANGE_CM) {
      lockDistanceCm = v;
      prefs.putFloat("lockDist", lockDistanceCm);
    }
  }
  handleConfigGet();
}

void handleInfo() {
  String json = "{";
  json += "\"ip\":\"" + WiFi.localIP().toString() + "\",";
  json += "\"mdns\":\"esp32-turret.local\",";
  json += "\"rssi\":" + String(WiFi.RSSI());
  json += "}";
  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);

  prefs.begin("turret", false);
  lockDistanceCm = prefs.getFloat("lockDist", 100.0f);

  pinMode(LASER_PIN, OUTPUT);
  digitalWrite(LASER_PIN, LOW);
  pinMode(TRIG_PIN, OUTPUT);
  digitalWrite(TRIG_PIN, LOW);
  pinMode(ECHO_PIN, INPUT);

  // Zayif pil kaynaginda ani akim sicramasini azaltmak icin:
  // once WiFi'yi baglan (servo/PWM daha aktif olmadan), sonra servolari baslat.
  // Boylece WiFi baglanti darbesi + servo hareket akimi ayni ana denk gelmiyor.
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_11dBm);  // varsayilan ~20dBm yerine dusuk guc: pik akimi azaltir
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("WiFi baglaniyor");
  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 20000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("IP adresi: ");
    Serial.println(WiFi.localIP());
    if (MDNS.begin("esp32-turret")) {
      Serial.println("mDNS hazir: http://esp32-turret.local");
    }
  } else {
    Serial.println("WiFi baglanamadi. SSID/sifreyi kontrol et. (Tarama+kilit yine calisir, radar sayfasi olmaz.)");
  }

  delay(200);  // WiFi baglanti darbesi otursun, sonra servo/PWM baslat

  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);
  panServo.setPeriodHertz(50);
  tiltServo.setPeriodHertz(50);
  panServo.attach(PAN_PIN, 500, 2400);
  tiltServo.attach(TILT_PIN, 500, 2400);
  tiltServo.write(FIXED_TILT);
  panServo.write(scanAngle);

  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.on("/config", HTTP_GET, handleConfigGet);
  server.on("/config", HTTP_POST, handleConfigPost);
  server.on("/info", handleInfo);
  server.begin();
  Serial.println("Web sunucu basladi.");
}

void loop() {
  unsigned long now = millis();

  if (now - lastPingTime >= PING_INTERVAL_MS) {
    lastPingTime = now;
    float d = readDistanceCm();
    if (d > 0) lastDistance = d;

    if (state == SCANNING) {
      if (d > 0 && d < lockDistanceCm) {
        state = LOCKED;
        digitalWrite(LASER_PIN, HIGH);
      }
    } else {  // LOCKED
      if (d <= 0 || d > lockDistanceCm + UNLOCK_MARGIN_CM) {
        state = SCANNING;
        digitalWrite(LASER_PIN, LOW);
      }
    }
  }

  if (state == SCANNING) {
    if (now - lastStepTime >= SCAN_STEP_MS) {
      lastStepTime = now;
      scanAngle += scanDir * SCAN_STEP;
      if (scanAngle >= SCAN_MAX) { scanAngle = SCAN_MAX; scanDir = -1; }
      if (scanAngle <= SCAN_MIN) { scanAngle = SCAN_MIN; scanDir = 1; }
      panServo.write(scanAngle);
    }
  }

  server.handleClient();
}
