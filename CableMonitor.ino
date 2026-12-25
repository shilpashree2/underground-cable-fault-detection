// Replace these three lines with your actual Blynk Template details
#define BLYNK_TEMPLATE_ID   "YOUR_TEMPLATE_ID"
#define BLYNK_TEMPLATE_NAME "Underground Cable Monitor"
#define BLYNK_AUTH_TOKEN    "YOUR_AUTH_TOKEN"

#define BLYNK_PRINT Serial

#include <WiFi.h>
#include <BlynkSimpleEsp32.h>
#include <Wire.h>
#include <U8g2lib.h>

// Wi-Fi Credentials
char ssid[] = "YOUR_WIFI_SSID";
char pass[] = "YOUR_WIFI_PASSWORD";

// ---------------- PIN DEFINITIONS ----------------
// Position Simulation Switches (SPDT)
const int SW1_PIN = 25;
const int SW2_PIN = 26;
const int SW3_PIN = 27;

// Status LEDs
const int GREEN_LED_PIN = 18;  // Normal Indicator
const int RED_LED_PIN   = 23;  // Fault Indicator

// Analog Sensing Inputs (ADC1)
const int W1_SENSE_PIN  = 32;  // Buried Wire W1 (Row B, 2.2k pull-down)
const int W2_SENSE_PIN  = 33;  // Buried Wire W2 (Row D, 10k pull-down + 47k leak probe)
const int DIV_REF_PIN   = 34;  // Reference Divider (47k / 10k)

// ---------------- THRESHOLDS (in Volts) ----------------
const float W1_OPEN_THRESHOLD  = 0.25;  // W1 Open if < 0.25 V
const float W2_OPEN_THRESHOLD  = 0.35;  // W2 Open if < 0.35 V
const float SHORT_DIFF_MAX     = 0.25;  // Short if |W1 - W2| < 0.25 V
const float LEAK_MAX_THRESHOLD = 1.47;  // Insulation Leak if W2 < 1.47 V (and not open/short)

// ---------------- OBJECTS & GLOBALS ----------------
// 0.96" SSD1306 128x64 I2C OLED (SDA = GPIO21, SCL = GPIO22)
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* reset=*/ U8X8_PIN_NONE, /* clock=*/ 22, /* data=*/ 21);

BlynkTimer timer;
String previousFaultState = "";

// Helper: Average 10 calibrated ADC millivolt readings
float readAveragedVoltage(int pin) {
  long sum_mV = 0;
  for (int i = 0; i < 10; i++) {
    sum_mV += analogReadMilliVolts(pin);
    delay(2);
  }
  return (sum_mV / 10.0) / 1000.0;  // Convert mV to Volts
}

// Helper: Update the 4-line SSD1306 OLED Display
void updateOLED(String statusLine, String detailLine, float vW1, float vW2) {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x12_tf);

  u8g2.drawStr(0, 12, "UNDERGROUND CABLE");
  u8g2.drawStr(0, 28, ("STATUS: " + statusLine).c_str());
  u8g2.drawStr(0, 44, detailLine.c_str());

  char voltBuf[32];
  snprintf(voltBuf, sizeof(voltBuf), "W1:%.2fV W2:%.2fV", vW1, vW2);
  u8g2.drawStr(0, 60, voltBuf);

  u8g2.sendBuffer();
}

// Main 1-second monitoring routine
void updateSystem() {
  // 1. Read position switches
  int s1 = digitalRead(SW1_PIN);
  int s2 = digitalRead(SW2_PIN);
  int s3 = digitalRead(SW3_PIN);
  int activeSwitchCount = s1 + s2 + s3;

  int faultPos = 0;
  String posText = "None";
  if (activeSwitchCount == 1) {
    if (s1) { faultPos = 1; posText = "Position 1"; }
    else if (s2) { faultPos = 2; posText = "Position 2"; }
    else if (s3) { faultPos = 3; posText = "Position 3"; }
  } else if (activeSwitchCount > 1) {
    faultPos = 4;
    posText = "Multiple";
  }

  // 2. Read calibrated analog voltages
  float vW1 = readAveragedVoltage(W1_SENSE_PIN);
  float vW2 = readAveragedVoltage(W2_SENSE_PIN);
  float vRef = readAveragedVoltage(DIV_REF_PIN);
  float vDiff = fabs(vW1 - vW2);

  // 3. Evaluate fault condition (strict priority order)
  bool isFault = false;
  String faultStatus = "NORMAL";
  String oledDetail = "Cable: W1 & W2 OK";

  bool w1Open = (vW1 < W1_OPEN_THRESHOLD);
  bool w2Open = (vW2 < W2_OPEN_THRESHOLD);

  if (w1Open && w2Open) {
    isFault = true;
    faultStatus = "W1 & W2 OPEN";
    oledDetail = "W1 & W2 OPEN";
  } else if (w1Open) {
    isFault = true;
    faultStatus = "W1 OPEN CIRCUIT";
    oledDetail = (faultPos > 0) ? ("W1 OPEN (Pos " + String(faultPos) + ")") : "W1 OPEN CIRCUIT";
  } else if (w2Open) {
    isFault = true;
    faultStatus = "W2 OPEN CIRCUIT";
    oledDetail = (faultPos > 0) ? ("W2 OPEN (Pos " + String(faultPos) + ")") : "W2 OPEN CIRCUIT";
  } else if (vDiff < SHORT_DIFF_MAX) {
    isFault = true;
    faultStatus = "SHORT CIRCUIT";
    oledDetail = "SHORT CIRCUIT";
  } else if (vW2 < LEAK_MAX_THRESHOLD) {
    isFault = true;
    faultStatus = "INSULATION LEAK";
    oledDetail = "INSULATION LEAK";
  } else if (faultPos > 0) {
    isFault = true;
    faultStatus = posText;
    oledDetail = "Loc: " + posText;
  }

  // 4. Drive Status LEDs
  if (isFault) {
    digitalWrite(GREEN_LED_PIN, LOW);
    digitalWrite(RED_LED_PIN, HIGH);
    updateOLED("FAULT", oledDetail, vW1, vW2);
  } else {
    digitalWrite(GREEN_LED_PIN, HIGH);
    digitalWrite(RED_LED_PIN, LOW);
    updateOLED("NORMAL", oledDetail, vW1, vW2);
  }

  // 5. Print telemetry to Serial Monitor for debugging
  Serial.printf("W1: %.2fV | W2: %.2fV | Ref: %.2fV | S1-S3: %d%d%d | Status: %s\n",
                vW1, vW2, vRef, s1, s2, s3, faultStatus.c_str());

  // 6. Push updates to Blynk IoT Virtual Pins V0–V5
  if (Blynk.connected()) {
    Blynk.virtualWrite(V0, faultStatus);
    Blynk.virtualWrite(V1, faultPos);
    Blynk.virtualWrite(V2, s1);
    Blynk.virtualWrite(V3, s2);
    Blynk.virtualWrite(V4, s3);
    Blynk.virtualWrite(V5, vRef);

    // Send push alert once per newly detected fault state
    if (isFault && faultStatus != previousFaultState) {
      Blynk.logEvent("cable_fault_detection", "Fault Detected: " + faultStatus);
    }
  }

  previousFaultState = faultStatus;
}

void setup() {
  Serial.begin(115200);

  // Configure GPIO Modes
  pinMode(SW1_PIN, INPUT);
  pinMode(SW2_PIN, INPUT);
  pinMode(SW3_PIN, INPUT);

  pinMode(GREEN_LED_PIN, OUTPUT);
  pinMode(RED_LED_PIN, OUTPUT);
  digitalWrite(GREEN_LED_PIN, LOW);
  digitalWrite(RED_LED_PIN, LOW);

  // Configure ADC resolution
  analogReadResolution(12);

  // Initialize OLED
  Wire.begin(21, 22);
  u8g2.begin();
  updateOLED("BOOTING", "Connecting WiFi...", 0.0, 0.0);

  // Connect to Wi-Fi & Blynk Cloud
  Blynk.begin(BLYNK_AUTH_TOKEN, ssid, pass);

  // Run updateSystem() every 1000 ms
  timer.setInterval(1000L, updateSystem);
}

void loop() {
  Blynk.run();
  timer.run();
}
