// Smart drainage system - Wokwi functional simulation
#include <WiFi.h>
#include <HTTPClient.h>

String API_KEY = "TFLQNAU5ZW7M9IUI";   // ThingSpeak Write API Key

// Pins
const int TRIG = 13, ECHO = 14, GAS = 34, PH = 35, FLOW_POT = 32;
const int FLOW_OUT = 25, FLOW_IN = 27, FAULT_SW = 26, PUMP = 18, ALERT_LED = 19;

// Settings (demo values, to be calibrated on real hardware)
const float TANK_CM = 100;            // sensor height above tank bottom
const float ON_LEVEL[3] = {30, 50, 70};
const float HYST = 5;                 // hysteresis in cm
const int   DUTY[4] = {0, 102, 178, 255};   // 0, 40, 70, 100 %
const float PH_LOW = 6.0, PH_HIGH = 9.0, LOW_FLOW = 1.5;
const int   GAS_LIMIT = 2000;
const unsigned long COOLDOWN = 60000, UPLOAD_GAP = 20000;

// Alerts: 0 high water, 1 gas, 2 pH, 3 blockage, 4 sensor fault
unsigned long lastAlert[5];
bool sent[5];

float samples[5];
int sampleNo = 0, speedStep = 0, blockCount = 0, toneHz = -1;
float level = 0;
volatile unsigned long pulses = 0;
unsigned long lastRead = 0, lastUpload = 0;

void IRAM_ATTR countPulse() { pulses++; }

float readDistance() {
  if (digitalRead(FAULT_SW) == LOW) return -1;   // fault test
  digitalWrite(TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(TRIG, LOW);
  long t = pulseIn(ECHO, HIGH, 30000);
  return t == 0 ? -1 : t / 58.0;
}

float median5() {
  float a[5];
  memcpy(a, samples, sizeof(a));
  for (int i = 0; i < 4; i++)
    for (int j = i + 1; j < 5; j++)
      if (a[j] < a[i]) { float x = a[i]; a[i] = a[j]; a[j] = x; }
  return a[2];
}

void alert(int id, bool active, String msg) {
  if (!active) return;
  if (sent[id] && millis() - lastAlert[id] < COOLDOWN) return;
  sent[id] = true;
  lastAlert[id] = millis();
  Serial.println("\n*** SIMULATED SMS ***");
  Serial.println(msg);
  Serial.println("Test location: https://maps.google.com/?q=18.4500,73.8800\n");
}

void setup() {
  Serial.begin(115200);
  pinMode(TRIG, OUTPUT); pinMode(ECHO, INPUT);
  pinMode(FAULT_SW, INPUT_PULLUP);
  pinMode(FLOW_IN, INPUT); pinMode(ALERT_LED, OUTPUT);
  ledcAttachChannel(PUMP, 5000, 8, 0);
  ledcAttachChannel(FLOW_OUT, 200, 10, 2);
  attachInterrupt(digitalPinToInterrupt(FLOW_IN), countPulse, RISING);
  float d = readDistance();
  for (int i = 0; i < 5; i++) samples[i] = d < 0 ? TANK_CM : d;
  WiFi.begin("Wokwi-GUEST", "", 6);
}

void loop() {
  // Simulated flow sensor: the knob sets the pulse frequency
  int knob = analogRead(FLOW_POT);
  int hz = knob < 200 ? 0 : map(knob, 200, 4095, 100, 590) / 10 * 10;
  if (hz != toneHz) { ledcWriteTone(FLOW_OUT, hz); toneHz = hz; }

  if (millis() - lastRead < 1000) return;
  float seconds = (millis() - lastRead) / 1000.0;
  lastRead = millis();

  noInterrupts(); unsigned long p = pulses; pulses = 0; interrupts();
  float flow = (p / seconds) * 60.0 / 5880.0;   // L/min

  // Water level with median filter
  float d = readDistance();
  bool fault = d < 0;
  if (!fault) {
    sampleNo++;
    if (sampleNo % 10 == 0) { d = 5; Serial.println("(fake noise spike added)"); }
    samples[sampleNo % 5] = d;
    level = constrain(TANK_CM - median5(), 0, TANK_CM);

    // Pump speed with hysteresis
    while (speedStep < 3 && level >= ON_LEVEL[speedStep]) speedStep++;
    while (speedStep > 0 && level < ON_LEVEL[speedStep - 1] - HYST) speedStep--;
  }   // on a fault, the last level and speed are kept
  ledcWrite(PUMP, DUTY[speedStep]);

  float ph = analogRead(PH) * 14.0 / 4095.0;
  int gas = analogRead(GAS);

  // Blockage: pump on but low flow for 3 readings
  if (!fault && speedStep > 0 && flow < LOW_FLOW) blockCount++;
  else blockCount = 0;

  bool high = level >= ON_LEVEL[2];
  bool gasBad = gas > GAS_LIMIT;
  bool phBad = ph < PH_LOW || ph > PH_HIGH;
  bool blocked = blockCount >= 3;

  alert(0, high, "HIGH WATER: " + String(level, 0) + " cm");
  alert(1, gasBad, "GAS WARNING: use protection, do not enter without checks");
  alert(2, phBad, "ABNORMAL pH: " + String(ph, 1));
  alert(3, blocked, "POSSIBLE BLOCKAGE: pump on but flow is low");
  alert(4, fault, "SENSOR FAULT: no echo from level sensor");
  digitalWrite(ALERT_LED, high || gasBad || phBad || blocked || fault);

  Serial.printf("Level %.0f cm | Flow %.1f L/min | pH %.1f | Gas %d | Pump %d%%%s\n",
                level, flow, ph, gas, DUTY[speedStep] * 100 / 255,
                fault ? " | FAULT" : "");

  // Cloud upload without stopping the loop with delay()
  if (WiFi.status() == WL_CONNECTED && millis() - lastUpload >= UPLOAD_GAP) {
    lastUpload = millis();
    HTTPClient http;
    http.setTimeout(3000);
    http.begin("http://api.thingspeak.com/update?api_key=" + API_KEY +
               "&field1=" + String(level) + "&field2=" + String(flow) +
               "&field3=" + String(ph) + "&field4=" + String(gas) +
               "&field5=" + String(DUTY[speedStep] * 100 / 255));
    int code = http.GET();
    Serial.println("Cloud upload, HTTP code " + String(code));
    http.end();
  }
}