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
const float LOCK_DISTANCE_CM   = 100.0f;    // bundan yakinsa kilitlen
const float UNLOCK_DISTANCE_CM = 120.0f;    // bundan uzaklasinca birak (histerezis)
const float MAX_RANGE_CM = 200.0f;          // radar ekraninda gosterilecek max mesafe
const int FIXED_TILT = 90;                  // tilt sabit acida durur

Servo panServo;
Servo tiltServo;
WebServer server(80);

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
  h1 { font-size: 14px; letter-spacing: 2px; text-transform: uppercase; color: #4dffa0; margin: 6px 0 14px; }
  .wrap { position: relative; width: 100%; max-width: 480px; }
  canvas { width: 100%; display: block; }
  #fg { position: absolute; top: 0; left: 0; }
  .hud { width: 100%; max-width: 480px; display: flex; justify-content: space-between; margin-top: 12px; font-size: 13px; }
  .stat { background: #0a1f14; border: 1px solid #1e4d33; border-radius: 6px; padding: 8px 14px; flex: 1; margin: 0 4px; text-align: center; }
  .stat .label { font-size: 10px; color: #4a9a70; letter-spacing: 1px; }
  .stat .value { font-size: 18px; color: #baffd4; margin-top: 2px; }
  .locked .value { color: #ff5b5b; }
</style>
</head>
<body>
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

async function poll() {
  try {
    const r = await fetch('/status', {cache: 'no-store'});
    const s = await r.json();
    maxRange = s.maxRange || maxRange;
    drawSweep(s.angle, s.dist, s.locked);
    document.querySelector('#statAngle .value').textContent = s.angle + '°';
    document.querySelector('#statDist .value').textContent = s.dist > 0 ? s.dist.toFixed(0)+' cm' : '--';
    const modeEl = document.getElementById('statMode');
    modeEl.querySelector('.value').textContent = s.locked ? 'KILITLI' : 'TARANIYOR';
    modeEl.classList.toggle('locked', s.locked);
  } catch (e) { /* baglanti gecici koparsa sessizce gec */ }
  setTimeout(poll, 150);
}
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
  json += "\"maxRange\":" + String(MAX_RANGE_CM, 0);
  json += "}";
  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);

  pinMode(LASER_PIN, OUTPUT);
  digitalWrite(LASER_PIN, LOW);
  pinMode(TRIG_PIN, OUTPUT);
  digitalWrite(TRIG_PIN, LOW);
  pinMode(ECHO_PIN, INPUT);

  ESP32PWM::allocateTimer(0);
  ESP32PWM::allocateTimer(1);
  panServo.setPeriodHertz(50);
  tiltServo.setPeriodHertz(50);
  panServo.attach(PAN_PIN, 500, 2400);
  tiltServo.attach(TILT_PIN, 500, 2400);
  tiltServo.write(FIXED_TILT);
  panServo.write(scanAngle);

  WiFi.mode(WIFI_STA);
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

  server.on("/", handleRoot);
  server.on("/status", handleStatus);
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
      if (d > 0 && d < LOCK_DISTANCE_CM) {
        state = LOCKED;
        digitalWrite(LASER_PIN, HIGH);
      }
    } else {  // LOCKED
      if (d <= 0 || d > UNLOCK_DISTANCE_CM) {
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
