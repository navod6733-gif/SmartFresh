
#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h> // ArduinoJson 7.x
#include <HTTPClient.h>
#include <WiFiClient.h>
#include "HX711.h"
#include <ESP32Servo.h>
#include <math.h>
#include <DHT.h>
#include <string.h>

// ========================================
// SMARTFRESH - 3 CONTAINER SYSTEM
// ========================================

// Wi-Fi settings: edit these locally; never commit real passwords.
const char* WIFI_SSID = "";
const char* WIFI_PASSWORD = "";
const char* HEALTH_URL = "";
const char* DEVICE_BASE = "";
const char* WEIGHT_URL = "";
// Same secret as DEVICE_KEY in the Spring Boot terminal. Do not commit it.
const char* DEVICE_KEY = ";

bool wifiWasConnected = false;
unsigned long lastWiFiReport = 0;

void startWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.println("Connecting to Wi-Fi...");
}

// No waiting loop: keep sensor sampling and gate safety checks running.
void updateWiFi() {
  bool connected = (WiFi.status() == WL_CONNECTED);
  if (connected && !wifiWasConnected) {
    Serial.println("Wi-Fi connected!");
    Serial.print("ESP32 IP address: ");
    Serial.println(WiFi.localIP());
  } else if (!connected && wifiWasConnected) {
    Serial.println("Wi-Fi disconnected.");
  }
  wifiWasConnected = connected;
  if (!connected && millis() - lastWiFiReport >= 10000UL) {
    lastWiFiReport = millis();
    Serial.println("Wi-Fi not connected yet. Check SSID, password and 2.4 GHz network.");
  }
}

const int NUM_CONTAINERS = 3;
// Normally-open momentary button between GPIO21 and GND; no external voltage.
// Optional local STOP button only; never required to start dispensing.
const int APPROVE_PIN = 21;
// DHT11: one ambient sensor for the whole pantry. GPIO22 is unused by the current design.
const int DHT_PIN = 22;
// Standalone nutrition scale (not an inventory slot, no servo).
const int NUTRITION_DT_PIN = 34; // input-only pin, HX711 drives DOUT
const int NUTRITION_SCK_PIN = 13;
const float NUTRITION_REF_G = 250.0f;
const float NUTRITION_CAL_MAX_SPREAD_G = 10.0f; // nutrition preview scale only
const unsigned long ENVIRONMENT_SYNC_MS = 30000UL;
DHT dht(DHT_PIN, DHT11);
unsigned long lastEnvironmentAttempt = 0;
Preferences prefs;
bool prefsReady=false;
bool verifiedStock[3]={}, stockMismatch[3]={};
String verifiedBatch[3];
bool controlSeen=false;
bool appStop=false, localStop=false;
String pendingDispenseId="", expectedDispenseId="", pendingJogId="", approveJogId="";
int pendingDispenseSlot=-1;
unsigned long previewAt=0;
String maintenanceId="", maintenanceAction="", maintenanceDetail="";
int maintenanceSlot=-1;
bool maintenanceDone=false, maintenanceSuccess=false;
unsigned long lastControl=0, jogAt=0;
bool jogActive=false;
void maintenanceResult(int i,bool success,const char* detail);
void updateControls();
void updateButton();
bool anySensorJob();
void stopLocally();
bool saveCalibration(int i);
void restoreCalibration();
bool postDevice(const String& path,const String& body,int& code,String& response);

// HX711 pins
const int DT_PINS[3]  = {25, 32, 27};
const int SCK_PINS[3] = {26, 33, 14};

// Servo pins
const int SERVO_PINS[3] = {18, 19, 23};

// Servo angles - individually adjustable
const int CLOSED_ANGLES[3] = {20, 20, 20};
const int OPEN_ANGLES[3] = {120, 120, 120};

// Calibration reference weights in grams
const float KNOWN_WEIGHT[3] = {250.0, 250.0, 250.0};

// Safety timeout
const unsigned long MAX_OPEN_TIME = 10000;

// ========================================
// OBJECTS AND VARIABLES
// ========================================

HX711 scales[3];
Servo servos[3];

float calibrationFactor[3] = {0, 0, 0};
float currentWeight[3] = {0, 0, 0};

long tareOffset[3] = {0, 0, 0};

bool calibrated[3] = {false, false, false};
bool tared[3] = {false, false, false};
bool weightValid[3] = {false, false, false};

bool sensorSeen[3] = {false, false, false};

unsigned long lastSample[3] = {0, 0, 0};

// Robust filtering: fixed-size, non-blocking batches, independent per scale.
const int NORMAL_SAMPLES = 15;
const int CAL_SAMPLES = 20;
const float MAX_BATCH_SPREAD_G = 4.0f; // central 60% of a batch; tune after hardware test
const float DISPLAY_DEADBAND_G = 1.0f; // display only; never used for dispensing
long rawSamples[3][CAL_SAMPLES];
int sampleCount[3] = {0, 0, 0};
float batchSpread[3] = {0, 0, 0};
float shownWeight[3] = {0, 0, 0};
bool shownValid[3] = {false, false, false};

// Monitoring channel: rolling mean of the latest three trimmed batches.
// Monitoring average is separate from the fresh control average below.
const int MONITOR_BATCHES = 3;
float monitorWindow[3][MONITOR_BATCHES] = {};
int monitorCount[3] = {}, monitorNext[3] = {};
float monitorWeight[3] = {};
unsigned long monitorAt[3] = {};
void resetMonitor(int i) {
  monitorCount[i] = 0;
  monitorNext[i] = 0;
}
void observeMonitor(int i, float g) {
  if (monitorCount[i] && millis() - monitorAt[i] > 4000UL) resetMonitor(i);
  monitorWindow[i][monitorNext[i]] = g;
  monitorNext[i] = (monitorNext[i] + 1) % MONITOR_BATCHES;
  if (monitorCount[i] < MONITOR_BATCHES) monitorCount[i]++;
  float sum = 0;
  for (int j = 0; j < monitorCount[i]; j++) sum += monitorWindow[i][j];
  monitorWeight[i] = sum / monitorCount[i];
  monitorAt[i] = millis();
}

// Sort a completed batch and discard the lowest/highest 20% of readings.
// 64-bit sum avoids overflowing even on a noisy 24-bit ADC.
long trimmedMean(long* values, int count, long& centralSpan) {
  for (int j = 1; j < count; j++) {
    long key = values[j];
    int k = j - 1;
    while (k >= 0 && values[k] > key) { values[k + 1] = values[k]; k--; }
    values[k + 1] = key;
  }
  int trim = count / 5;
  int64_t sum = 0;
  for (int j = trim; j < count - trim; j++) sum += values[j];
  centralSpan = values[count - trim - 1] - values[trim];
  return (long)(sum / (count - 2 * trim));
}

void smoothDisplay(int i, float g) {
  // Snap to large real changes; suppress small flicker only on the serial display.
  if (!shownValid[i] || fabsf(g - shownWeight[i]) > 8.0f) shownWeight[i] = g;
  else if (fabsf(g - shownWeight[i]) > DISPLAY_DEADBAND_G) shownWeight[i] += 0.4f * (g - shownWeight[i]);
  shownValid[i] = true;
}

// Calibration states
enum Mode {
  NORMAL,
  TARING,
  CALIBRATING
};

// Explicit prototype: Arduino auto-prototypes cannot precede the Mode type.
void startNutritionJob(Mode next);

Mode mode[3] = {NORMAL, NORMAL, NORMAL};

unsigned long jobStart[3] = {0, 0, 0};

// Servo state
int activeGate = -1;
unsigned long gateOpenTime = 0;

// Serial communication
String serialCommand = "";

unsigned long lastPrint = 0;

// Live reporting is opt-in per container after calibration and inventory reconciliation.
// Remote dispensing automatically claims the exact app request advertised by the backend.
int armedSlot = -1, remoteSlot = -1;
bool faultLocked = false, abortRequested = false;
unsigned long armedAt = 0;
bool reporting[3] = {false, false, false};
uint8_t stableCount[3] = {0, 0, 0};
float stableWindow[3][3] = {};
unsigned long lastAverage[3] = {0, 0, 0};
unsigned long lastGateMotion = 0;
unsigned long lastUpload = 0;
int nextSlot = 0;
const unsigned long SETTLE_MS = 1500;
const unsigned long UPLOAD_MS = 4000; // global spacing between HTTP weight requests
const unsigned long INVENTORY_SYNC_MS = 20000UL; // per verified container
unsigned long lastSlotUpload[NUM_CONTAINERS] = {};
const float CONTROL_MAX_BATCH_SPREAD_G = 25.0f; // gross-noise cutoff, not precision stability
const float CONTROL_MAX_WINDOW_SPREAD_G = 25.0f; // reject gross changes during averaging

void resetStability() {
  for (int j = 0; j < NUM_CONTAINERS; j++) {
    stableCount[j] = 0;
    weightValid[j] = false;
    shownValid[j] = false;
    resetMonitor(j);
    if (mode[j] == NORMAL) sampleCount[j] = 0;
  }
  lastGateMotion = millis();
}

// Save a single versioned record per container. No periodic flash writes.
struct SavedCalibration { uint32_t magic; int32_t offset; float factor; uint8_t flags; };
const uint32_t CAL_MAGIC=0x53464331;
bool saveCalibration(int i) {
  if(!prefsReady) {faultLocked=true;reporting[i]=false;return false;}
  char key[8]; snprintf(key,sizeof(key),"slot%d",i+1);
  SavedCalibration r={}; r.magic=CAL_MAGIC; r.offset=tareOffset[i]; r.factor=calibrationFactor[i];
  r.flags=(tared[i]?1:0)|(calibrated[i]?2:0)|(reporting[i]?4:0);
  if(prefs.putBytes(key,&r,sizeof(r))==sizeof(r)) return true;
  prefs.remove(key); Serial.println("NVS write failed: reporting disabled; inspect storage.");
  reporting[i]=false; verifiedStock[i]=false; faultLocked=true; return false;
}
// Dedicated state for the fourth HX711. Never index the 3-container arrays with 3.
HX711 nutritionScale;
Mode nutritionMode=NORMAL;
long nutritionOffset=0, nutritionSamples[CAL_SAMPLES];
float nutritionFactor=0, nutritionGrams=0;
bool nutritionTared=false, nutritionCalibrated=false, nutritionValid=false, nutritionSeen=false;
int nutritionCount=0;
unsigned long nutritionSampleAt=0, nutritionAverageAt=0, nutritionJobAt=0, nutritionPrintAt=0;
void invalidateNutrition(){nutritionValid=false; nutritionCount=0;}
bool nutritionFresh(){return nutritionCalibrated && nutritionTared && nutritionValid && nutritionMode==NORMAL &&
  activeGate<0 && remoteSlot<0 && armedSlot<0 && millis()-lastGateMotion>=SETTLE_MS &&
  millis()-nutritionSampleAt<=2000UL && millis()-nutritionAverageAt<=4000UL;}
bool saveNutrition(){
  if(!prefsReady){nutritionTared=false;nutritionCalibrated=false;invalidateNutrition();return false;}
  SavedCalibration r={};r.magic=CAL_MAGIC;r.offset=nutritionOffset;r.factor=nutritionFactor;
  r.flags=(nutritionTared?1:0)|(nutritionCalibrated?2:0);
  if(prefs.putBytes("nutrition4",&r,sizeof(r))==sizeof(r))return true;
  prefs.remove("nutrition4");nutritionTared=false;nutritionCalibrated=false;invalidateNutrition();return false;
}
void restoreNutrition(){
  SavedCalibration r={};
  if(!prefsReady||prefs.getBytesLength("nutrition4")!=sizeof(r)||prefs.getBytes("nutrition4",&r,sizeof(r))!=sizeof(r)||r.magic!=CAL_MAGIC||r.offset < -8388608L||r.offset>8388607L)return;
  nutritionOffset=r.offset;nutritionTared=(r.flags&1)!=0;
  nutritionCalibrated=nutritionTared&&(r.flags&2)&&isfinite(r.factor)&&fabsf(r.factor)>0.01f;
  nutritionFactor=nutritionCalibrated?r.factor:0;
}
void endNutritionJob(bool ok,const char* detail){
  nutritionMode=NORMAL;invalidateNutrition();maintenanceResult(3,ok,detail);
  Serial.printf("Nutrition scale: %s\n",detail);
}
void startNutritionJob(Mode next){
  if(!prefsReady||appStop||localStop||faultLocked||activeGate>=0||remoteSlot>=0||armedSlot>=0||anySensorJob()||
      (next==CALIBRATING&&!nutritionTared)){
    maintenanceResult(3,false,"Scale busy or stopped; tare before calibration");Serial.println("Nutrition scale: operation refused");return;
  }
  nutritionMode=next;nutritionJobAt=millis();invalidateNutrition();
  Serial.println(next==TARING?"Nutrition scale: taring empty platform":"Nutrition scale: calibrating with 250 g");
}
void updateNutritionScale(){
  unsigned long now=millis();
  if(nutritionMode!=NORMAL&&(now-nutritionJobAt>8000UL||appStop||localStop||faultLocked)){
    endNutritionJob(false,"Scale operation timed out or stopped; retry");return;
  }
  // Never read the extra ADC while a gate is moving or a dispense is active.
  if(activeGate>=0||remoteSlot>=0||armedSlot>=0||now-lastGateMotion<SETTLE_MS){invalidateNutrition();return;}
  if(nutritionSeen&&now-nutritionSampleAt>2000UL)invalidateNutrition();
  if(!nutritionScale.is_ready())return;
  long raw=nutritionScale.read();nutritionSeen=true;nutritionSampleAt=millis();
  if(raw<=-8388608L||raw>=8388607L){invalidateNutrition();return;}
  int required=nutritionMode==NORMAL?NORMAL_SAMPLES:CAL_SAMPLES;
  nutritionSamples[nutritionCount++]=raw;
  if(nutritionCount<required)return;
  long span=0;long average=trimmedMean(nutritionSamples,required,span);nutritionCount=0;
  if(nutritionMode==TARING){
    if(nutritionCalibrated&&(float)span/fabsf(nutritionFactor)>NUTRITION_CAL_MAX_SPREAD_G){endNutritionJob(false,"Empty platform is moving; tare again");return;}
    Serial.printf("Nutrition tare: raw=%ld, span=%ld\n",average,span);
    nutritionOffset=average;nutritionTared=true;
    bool ok=saveNutrition();endNutritionJob(ok,ok?"Tare saved. For first setup place 250 g and calibrate.":"Scale storage write failed");return;
  }
  if(nutritionMode==CALIBRATING){
    float factor=(float)(average-nutritionOffset)/NUTRITION_REF_G;
    Serial.printf("Nutrition calibration: tare=%ld, loaded=%ld, factor=%.6f, raw span=%ld\n",nutritionOffset,average,factor,span);
    if(!isfinite(factor)||fabsf(factor)<=0.01f){endNutritionJob(false,"Calibration failed: no usable change from tare; check reference and wiring");return;}
    float spreadG=(float)span/fabsf(factor);
    Serial.printf("Nutrition calibration spread: %.2f g (limit %.1f g)\n",spreadG,NUTRITION_CAL_MAX_SPREAD_G);
    if(!isfinite(spreadG)||spreadG>NUTRITION_CAL_MAX_SPREAD_G){endNutritionJob(false,"Calibration failed: readings too noisy; keep scale still and check wiring");return;}
    nutritionFactor=factor;nutritionCalibrated=true;bool ok=saveNutrition();
    endNutritionJob(ok,ok?"Nutrition scale calibration saved":"Scale storage write failed");return;
  }
  if(!nutritionCalibrated||!nutritionTared){nutritionValid=false;return;}
  float g=(float)(average-nutritionOffset)/nutritionFactor;
  nutritionValid=isfinite(g)&&g>=-2.0f&&g<=5000.0f;
  if(!nutritionValid)return;
  nutritionGrams=fmaxf(0.0f,g);nutritionAverageAt=millis();
  if(millis()-nutritionPrintAt>=3000UL){nutritionPrintAt=millis();Serial.printf("Nutrition scale: %.1f g\n",nutritionGrams);}
}
void restoreCalibration() {
  prefsReady=prefs.begin("smartfresh",false);
  if(!prefsReady){Serial.println("Cannot open calibration storage. Hardware locked.");faultLocked=true;return;}
  for(int i=0;i<3;i++){
    char key[8];snprintf(key,sizeof(key),"slot%d",i+1); SavedCalibration r={};
    if(prefs.getBytesLength(key)!=sizeof(r)||prefs.getBytes(key,&r,sizeof(r))!=sizeof(r)||r.magic!=CAL_MAGIC||r.offset < -8388608L||r.offset>8388607L)continue;
    tared[i]=(r.flags&1)!=0; tareOffset[i]=r.offset;
    calibrated[i]=tared[i]&&(r.flags&2)&&isfinite(r.factor)&&fabsf(r.factor)>0.01f;
    calibrationFactor[i]=calibrated[i]?r.factor:0;
    reporting[i]=calibrated[i]&&(r.flags&4);verifiedStock[i]=false;
    Serial.printf("Slot %d: saved calibration %s; reporting %s (stock verification first).\n",i+1,calibrated[i]?"restored":"needed",reporting[i]?"enabled":"paused");
  }
}

void observeStableWeight(int i) {
  unsigned long now = millis();
  float g = currentWeight[i]; // fresh trimmed batch, not the display filter
  if (activeGate != -1 || now - lastGateMotion < SETTLE_MS ||
      !isfinite(g) || g < (remoteSlot == i ? -2.0f : 5.0f) || g > 5000.0f) {
    stableCount[i] = 0;
    lastAverage[i] = now;
    return;
  }
  if (now - lastAverage[i] > 4000UL) stableCount[i] = 0;
  lastAverage[i] = now;
  // Three fresh trimmed batches, averaged even if they differ by more than 2 g.
  if (stableCount[i] == 3) {
    stableWindow[i][0] = stableWindow[i][1];
    stableWindow[i][1] = stableWindow[i][2];
    stableCount[i] = 2;
  }
  stableWindow[i][stableCount[i]++] = g;
  float lo = g, hi = g, sum = 0;
  for (int j = 0; j < stableCount[i]; j++) {
    lo = fminf(lo, stableWindow[i][j]);
    hi = fmaxf(hi, stableWindow[i][j]);
    sum += stableWindow[i][j];
  }
  if (hi - lo > CONTROL_MAX_WINDOW_SPREAD_G) {
    stableWindow[i][0] = g;
    stableCount[i] = 1;
  } else if (stableCount[i] == 3) {
    currentWeight[i] = sum / 3.0f;
  }
}

bool canReport(int i) {
  unsigned long now = millis();
  if (activeGate != -1 || now - lastGateMotion < SETTLE_MS) return false;
  for (int j = 0; j < NUM_CONTAINERS; j++) {
    if (mode[j] != NORMAL) return false;
  }
  return !appStop && !localStop && verifiedStock[i] && calibrated[i] && tared[i] && weightValid[i] && sensorSeen[i] &&
         stableCount[i] >= 3 && now - lastSample[i] <= 2000UL &&
         now - lastAverage[i] <= 4000UL && isfinite(currentWeight[i]) &&
         currentWeight[i] >= 5.0f && currentWeight[i] <= 5000.0f;
}

bool canMonitor(int i) {
  unsigned long now = millis();
  if (activeGate != -1 || now - lastGateMotion < SETTLE_MS) return false;
  for (int j = 0; j < NUM_CONTAINERS; j++) if (mode[j] != NORMAL) return false;
  return calibrated[i] && tared[i] && sensorSeen[i] &&
         monitorCount[i] == MONITOR_BATCHES && now - lastSample[i] <= 2000UL &&
         now - monitorAt[i] <= 4000UL && isfinite(monitorWeight[i]) &&
         monitorWeight[i] >= 5.0f && monitorWeight[i] <= 5000.0f;
}

void enableReporting(int i) {
  if (!canMonitor(i)) {
    Serial.println("Not ready: tare, calibrate, load at least 5 g and allow three average batches to fill.");
    return;
  }
  reporting[i] = true; verifiedStock[i]=false; stockMismatch[i]=false;
  if(!saveCalibration(i))return;
  Serial.printf("Average weight reporting enabled for slot %d. Check physical stock if readings fluctuate.\n", i + 1);
}

void disableReporting() {
  for (int i = 0; i < NUM_CONTAINERS; i++) { if(reporting[i]){reporting[i]=false;saveCalibration(i);} verifiedStock[i]=false; }
  Serial.println("All live weight reporting disabled.");
}

// At most one bounded HTTP request per interval, and only with gates closed.
void uploadLiveWeights() {
  if (faultLocked || !controlSeen || appStop || localStop || maintenanceId.length() || remoteSlot != -1 || armedSlot != -1 || WiFi.status() != WL_CONNECTED || activeGate != -1 ||
      millis() - lastUpload < UPLOAD_MS) return;
  for (int n = 0; n < NUM_CONTAINERS; n++) {
    int i = (nextSlot + n) % NUM_CONTAINERS;
    if (!reporting[i] || !canMonitor(i)) continue;
    // Initial stock verification is not delayed by the 20-second cadence.
    // Routine inventory readings are limited independently for each slot.
    unsigned long now = millis();
    if (verifiedStock[i] && now - lastSlotUpload[i] < INVENTORY_SYNC_MS) continue;
    lastUpload = now;
    lastSlotUpload[i] = now;
    nextSlot = (i + 1) % NUM_CONTAINERS;
    if (String(DEVICE_KEY) == "YOUR_DEVICE_KEY" || strlen(DEVICE_KEY) == 0) {
      Serial.println("Set DEVICE_KEY before sending real readings.");
      disableReporting();
      return;
    }
    WiFiClient client;
    HTTPClient http;
    http.setConnectTimeout(1500);
    http.setTimeout(1500);
    if (!http.begin(client, WEIGHT_URL)) {
      Serial.println("Could not initialize weight request.");
      return;
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader("X-Device-Key", DEVICE_KEY);
    // Legacy backend requires stable=true to accept an inventory reading.
    // In this opt-in monitoring mode it means an accepted averaged estimate,
    // NOT a guarantee of physical stability or permission to dispense.
    String body = String("{\"slot\":") + String(i + 1) +
                  ",\"grams\":" + String(monitorWeight[i], 2) + ",\"stable\":true,\"verify_only\":" + (verifiedStock[i]?"false":"true") + ",\"batch_id\":\""+verifiedBatch[i]+"\"}";
    int code = http.POST(body);
    Serial.printf("Slot %d | AVG %.2f g | HTTP %d\n", i + 1, monitorWeight[i], code);
    if (code > 0) {
      String response=http.getString(); Serial.println(response);
      if(code==200) { JsonDocument d; if(!deserializeJson(d,response)){
        if(d["verified"]|false){verifiedBatch[i]=d["batch_id"]|"";verifiedStock[i]=verifiedBatch[i].length()>0;}
        else if((d["verify_again"]|false)||(d["no_batch"]|false)){verifiedStock[i]=false;verifiedBatch[i]="";}
        else if(d["stock_mismatch"]|false){stockMismatch[i]=true;reporting[i]=false;saveCalibration(i);Serial.println("Stock mismatch: reconcile actual food weight and resume in app.");}
      }}
    } else Serial.println(http.errorToString(code));
    http.end();
    if (code == 401 || code == 403 || code == 409) {
      Serial.println("Check device key, account and simulation mode before re-enabling.");
      disableReporting();
    }
    return;
  }
}

// ========================================
// PRINT AVAILABLE COMMANDS
// ========================================

void printCommands() {

  Serial.println();
  Serial.println("==============================");
  Serial.println("SMARTFRESH - 3 CONTAINERS");
  Serial.println("==============================");

  Serial.println("TARE:");
  Serial.println("t1 - Tare container 1");
  Serial.println("t2 - Tare container 2");
  Serial.println("t3 - Tare container 3");

  Serial.println();
  Serial.println("CALIBRATION:");
  Serial.println("c1 - Calibrate container 1");
  Serial.println("c2 - Calibrate container 2");
  Serial.println("c3 - Calibrate container 3");

  Serial.println();
  Serial.println("OPEN GATES:");
  Serial.println("o1 - Open gate 1");
  Serial.println("o2 - Open gate 2");
  Serial.println("o3 - Open gate 3");

  Serial.println();
  Serial.println("CLOSE GATES:");
  Serial.println("s1 - Close gate 1");
  Serial.println("s2 - Close gate 2");
  Serial.println("s3 - Close gate 3");

  Serial.println();
  Serial.println("stop - Close all gates");
  Serial.println("help - Show commands");
  Serial.println("net - Test SmartFresh backend connection (gates closed)");
  Serial.println("w1/w2/w3 - Enable live reporting for a calibrated, loaded slot");
  Serial.println("off - Disable live weight reporting for all slots");
  Serial.println("Dispense from the app; r1/r2/r3 are no longer needed.");
  Serial.println("Normal operation: app-only dispensing; GPIO21 optional local stop");
  Serial.println("stop - Disarm, close gates and stop reporting; reconcile interrupted jobs if needed");

  Serial.println("==============================");
}

// ========================================
// SETUP
// ========================================

void setup() {

  Serial.begin(115200);
  pinMode(APPROVE_PIN,INPUT_PULLUP);
  dht.begin();
  Serial.println("DHT11 ambient sensor on GPIO22; reports every 30 seconds when idle.");

  // Initialize all HX711 modules
  for (int i = 0; i < NUM_CONTAINERS; i++) {

    scales[i].begin(DT_PINS[i], SCK_PINS[i]);
  }

  // Initialize all servo motors
  for (int i = 0; i < NUM_CONTAINERS; i++) {

    servos[i].setPeriodHertz(50);

    servos[i].attach(
      SERVO_PINS[i],
      750,
      2250
    );

    // Start with all gates closed
    servos[i].write(CLOSED_ANGLES[i]);
  }

  Serial.println("SmartFresh - STAGED TIMED / 5-5000 g / max 5 sec per opening");
  Serial.println("All gates closed. Dispense from the app; no local approval required.");

  lastGateMotion=millis();
  restoreCalibration();
  nutritionScale.begin(NUTRITION_DT_PIN,NUTRITION_SCK_PIN);
  restoreNutrition();
  Serial.println("Nutrition scale: DOUT GPIO34, SCK GPIO13; t4/c4 or Food preview controls");
  printCommands();
  startWiFi();
}

// ========================================
// START TARE
// ========================================

void tareContainer(int i) {

  if (activeGate != -1) {
    Serial.println("Close the gate before taring!");
    return;
  }

  if (mode[i] != NORMAL) {
    Serial.println("Sensor operation already running.");
    return;
  }

  reporting[i] = false;
  stableCount[i] = 0;
  resetMonitor(i);
  shownValid[i] = false;
  tared[i] = false;
  weightValid[i] = false;

  sampleCount[i] = 0;

  verifiedStock[i]=false; stockMismatch[i]=false;
  if(!saveCalibration(i)){maintenanceResult(i,false,"NVS write failed");return;}
  mode[i] = TARING;
  jobStart[i] = millis();

  Serial.print("Taring container ");
  Serial.println(i + 1);
}

// ========================================
// START CALIBRATION
// ========================================

void calibrateContainer(int i) {

  if (activeGate != -1) {
    Serial.println("Close the gate before calibration!");
    return;
  }

  if (mode[i] != NORMAL) {
    Serial.println("Sensor operation already running.");
    return;
  }

  if (!tared[i]) {

    Serial.print("Tare container ");
    Serial.print(i + 1);
    Serial.println(" first!");

    return;
  }

  reporting[i] = false;
  stableCount[i] = 0;
  resetMonitor(i);
  shownValid[i] = false;
  calibrated[i] = false;
  weightValid[i] = false;

  sampleCount[i] = 0;

  verifiedStock[i]=false; stockMismatch[i]=false;
  if(!saveCalibration(i)){maintenanceResult(i,false,"NVS write failed");return;}
  mode[i] = CALIBRATING;
  jobStart[i] = millis();

  Serial.print("Calibrating container ");
  Serial.println(i + 1);
}

// ========================================
// READ ALL LOAD CELLS
// ========================================

void updateLoadCells() {
  for (int i = 0; i < NUM_CONTAINERS; i++) {
    unsigned long now = millis();
    if (mode[i] != NORMAL && now - jobStart[i] > 8000UL) {
      Serial.printf("Sensor %d operation timed out!\n", i + 1);
      maintenanceResult(i,false,"Sensor operation timed out");
      mode[i] = NORMAL;
      sampleCount[i] = 0;
      resetMonitor(i);
      stableCount[i] = 0;
      weightValid[i] = false;
    }
    if (sensorSeen[i] && now - lastSample[i] > 2000UL) {
      sampleCount[i] = 0;
      resetMonitor(i);
      stableCount[i] = 0;
      weightValid[i] = false;
      shownValid[i] = false;
    }
    if (!scales[i].is_ready()) continue;
    long raw = scales[i].read();
    sensorSeen[i] = true;
    lastSample[i] = millis();

    // Reject ADC saturation rather than allowing a faulty measurement to open a gate.
    if (raw <= -8388608L || raw >= 8388607L) {
      if (remoteSlot==i && activeGate==i) abortRequested=true;
      sampleCount[i] = 0;
      resetMonitor(i);
      stableCount[i] = 0;
      weightValid[i] = false;
      continue;
    }
    // Ignore motor movement and its settling interval. All accepted samples are new.
    if (mode[i] == NORMAL && (activeGate != -1 || millis() - lastGateMotion < SETTLE_MS)) {
      sampleCount[i] = 0;
      resetMonitor(i);
      stableCount[i] = 0;
      weightValid[i] = false;
      continue;
    }
    int required = mode[i] == NORMAL ? NORMAL_SAMPLES : CAL_SAMPLES;
    rawSamples[i][sampleCount[i]++] = raw;
    if (sampleCount[i] < required) continue;
    long span = 0;
    long average = trimmedMean(rawSamples[i], required, span);
    sampleCount[i] = 0;

    if (mode[i] == TARING) {
      tareOffset[i] = average;
      tared[i] = true;
      currentWeight[i] = 0;
      // Do not reuse an old reading; get a full fresh batch before reporting.
      weightValid[i] = false;
      shownValid[i] = false;
      mode[i] = NORMAL;
      bool saved=saveCalibration(i);
      maintenanceResult(i,saved,saved?"Tare saved. Place 250 g, then calibrate.":"NVS write failed");
      Serial.printf("Container %d tare completed!\n", i + 1);
      Serial.printf("Place %.1f g on the platform. Type c%d to calibrate.\n", KNOWN_WEIGHT[i], i + 1);
      continue;
    }
    if (mode[i] == CALIBRATING) {
      calibrationFactor[i] = (float)(average - tareOffset[i]) / KNOWN_WEIGHT[i];
      calibrated[i] = isfinite(calibrationFactor[i]) && fabsf(calibrationFactor[i]) > 0.01f;
      if (calibrated[i] && (float)span / fabsf(calibrationFactor[i]) > MAX_BATCH_SPREAD_G) {
        calibrated[i] = false;
        Serial.println("Calibration weight unstable. Keep platform still and retry.");
      }
      bool saved=saveCalibration(i);
      maintenanceResult(i,calibrated[i]&&saved,calibrated[i]&&saved?"Calibration saved. Remove reference weight before resuming.":"Calibration or NVS write failed");
      if (calibrated[i]) Serial.printf("Container %d calibrated! Factor: %.6f\n", i + 1, calibrationFactor[i]);
      else Serial.println("Calibration failed! Check reference weight and wiring.");
      weightValid[i] = false;
      shownValid[i] = false;
      mode[i] = NORMAL;
      continue;
    }
    if (!calibrated[i] || !tared[i]) continue;
    float g = (float)(average - tareOffset[i]) / calibrationFactor[i];
    batchSpread[i] = (float)span / fabsf(calibrationFactor[i]);
    // Monitoring accepts a plausible trimmed batch even if its spread is wide.
    // Reject only gross noise in the control channel; use the mean of fresh batches.
    if (isfinite(g) && isfinite(batchSpread[i]) && g >= -2.0f && g <= 5000.0f) {
      observeMonitor(i, g);
    } else {
      resetMonitor(i);
    }
    if (!isfinite(g) || !isfinite(batchSpread[i]) || batchSpread[i] > CONTROL_MAX_BATCH_SPREAD_G || g < -2.0f || g > 5000.0f) {
      stableCount[i] = 0;
      weightValid[i] = false;
      continue;
    }
    currentWeight[i] = g;
    weightValid[i] = true;
    observeStableWeight(i);
    smoothDisplay(i, currentWeight[i]);
  }
}

// ========================================
// OPEN INDIVIDUAL GATE
// ========================================

void openGate(int i) {
  if(nutritionMode!=NORMAL){Serial.println("Wait for nutrition scale calibration");return;}
  if(appStop||localStop||faultLocked){Serial.println("Motor stopped/locked.");return;}

  // Prevent opening during calibration
  for (int j = 0; j < NUM_CONTAINERS; j++) {

    if (mode[j] != NORMAL) {
      Serial.println("Wait for calibration or tare!");
      return;
    }
  }

  // Only allow one gate open at a time
  if (activeGate != -1) {

    Serial.println("Another gate is already open.");
    Serial.println("Close it first or type stop.");

    return;
  }

  resetStability();
  servos[i].write(OPEN_ANGLES[i]);

  activeGate = i;
  gateOpenTime = millis();

  Serial.print("GATE ");
  Serial.print(i + 1);
  Serial.println(" OPENED!");
}

// ========================================
// CLOSE INDIVIDUAL GATE
// ========================================

void closeGate(int i) {

  servos[i].write(CLOSED_ANGLES[i]);
  resetStability();

  if (activeGate == i) {
    activeGate = -1;
  }

  Serial.print("GATE ");
  Serial.print(i + 1);
  Serial.println(" CLOSED!");
}

// ========================================
// CLOSE ALL GATES
// ========================================

void closeAllGates() {

  for (int i = 0; i < NUM_CONTAINERS; i++) {

    servos[i].write(CLOSED_ANGLES[i]);
  }

  activeGate = -1;
  resetStability();

  Serial.println("ALL GATES CLOSED!");
}

// ========================================
// SERVO SAFETY TIMEOUT
// ========================================

void checkGateTimeout() {

  if (activeGate != -1) {

    if (millis() - gateOpenTime >= MAX_OPEN_TIME) {

      Serial.println("Gate safety timeout!");

      closeGate(activeGate);
    }
  }
}

// ========================================
// HANDLE SERIAL COMMANDS
// ========================================

// Read-only network test; never perform HTTP while a gate is open.
void testBackendConnection() {
  if (activeGate != -1) {
    Serial.println("Close all gates before the network test (stop).");
    return;
  }
  for (int i = 0; i < NUM_CONTAINERS; i++) {
    if (mode[i] != NORMAL) {
      Serial.println("Wait until tare/calibration finishes.");
      return;
    }
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi not connected. Check SSID and password.");
    return;
  }
  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(2000);
  http.setTimeout(2000);
  Serial.print("Testing: ");
  Serial.println(HEALTH_URL);
  if (!http.begin(client, HEALTH_URL)) {
    Serial.println("Unable to initialize HTTP connection.");
    return;
  }
  int code = http.GET();
  Serial.print("HTTP status: ");
  Serial.println(code);
  if (code == 200) {
    String response = http.getString();
    Serial.println(response);
    Serial.println("Backend reachable from ESP32!");
  } else if (code < 0) {
    Serial.println(http.errorToString(code));
  } else {
    Serial.println("Unexpected HTTP response; check backend address and logs.");
  }
  http.end();
}

// ================ SUPERVISED REMOTE DISPENSING ================
// Never send HTTP while a gate is open. Only one exact app request at a time.
// A reset leaves the backend command running, which blocks any new claim.
// Reconcile on the app after physically isolating the hardware. Never replay.
enum RemotePhase { REMOTE_IDLE, PULSE_OPEN, SETTLING, ACKNOWLEDGE };
RemotePhase remotePhase = REMOTE_IDLE;
String remoteId = "";
float startWeight = 0, targetGrams = 0, recordedStock = 0, previousLoss = 0;
float resultGrams = 0;
bool resultSuccess = false;
int noFlow = 0, pulses = 0;
unsigned long remoteStart = 0, phaseStart = 0, pulseLength = 0, lastPoll = 0, lastAck = 0;
const unsigned long REMOTE_LIMIT = 1200000UL; // 20 minute supervised operation ceiling
const unsigned long ARM_LIMIT = 10000UL; // short-lived internal claim, not user approval
const unsigned long FINAL_SETTLE_LIMIT = 12000UL;
const float TARGET_TOLERANCE = 2.0f;
// Supervised timed operation: <=100 g uses one opening; larger requests use measured stages.
// Tune each slot independently after weighing actual portions. This is an estimate.
const float FLOW_G_PER_SECOND[NUM_CONTAINERS] = {20.0f, 20.0f, 20.0f};
const float TIMED_MIN_G = 5.0f;
const float TIMED_MAX_G = 5000.0f; // logical request ceiling, not a physical load rating
const float STAGE_MAX_G = 100.0f;
const unsigned long TOTAL_OPEN_LIMIT_MS = 300000UL;
const int MAX_STAGES = 75;
unsigned long totalOpenMs = 0;
float stageTarget = 0.0f;
const unsigned long TIMED_MAX_OPEN_MS = 5000UL;
unsigned long timedOpeningMs(int slot, float grams) {
  if (slot < 0 || slot >= NUM_CONTAINERS || !isfinite(grams) ||
      grams < TIMED_MIN_G || grams > STAGE_MAX_G) return 0;
  const float rate = FLOW_G_PER_SECOND[slot];
  if (!isfinite(rate) || rate <= 0.0f) return 0;
  const float ms = (grams / rate) * 1000.0f;
  if (!isfinite(ms) || ms < 1.0f || ms > (float)TIMED_MAX_OPEN_MS ||
      ms >= (float)MAX_OPEN_TIME) return 0;
  return (unsigned long)lroundf(ms);
}

bool postDevice(const String& path, const String& body, int& code, String& response) {
  code = -1;
  if (activeGate != -1 || WiFi.status() != WL_CONNECTED ||
      strlen(DEVICE_KEY) == 0 || String(DEVICE_KEY) == "YOUR_DEVICE_KEY") return false;
  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(1200);
  http.setTimeout(1500);
  if (!http.begin(client, String(DEVICE_BASE) + path)) return false;
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Key", DEVICE_KEY);
  code = http.POST(body);
  if (code > 0) response = http.getString();
  http.end();
  return code == 200;
}

void lockForReconciliation(const char* reason) {
  closeAllGates();
  armedSlot = -1;
  remoteSlot = -1;
  remotePhase = REMOTE_IDLE;
  faultLocked = true;
  disableReporting();
  Serial.println(reason);
  Serial.println("Remote operation locked. Physically isolate hardware, reconcile any running command in app, then restart/recalibrate. Do not replay.");
}

bool stableRemoteWeight(int i) {
  unsigned long now = millis();
  return activeGate == -1 && now-lastGateMotion >= SETTLE_MS && mode[i] == NORMAL &&
    calibrated[i] && tared[i] && weightValid[i] && sensorSeen[i] &&
    stableCount[i]>=3 && now-lastSample[i]<=2000UL && now-lastAverage[i]<=4000UL &&
    isfinite(currentWeight[i]) && currentWeight[i]>=-2.0f && currentWeight[i]<=5000.0f;
}

void armRemote(int i) {
  if (faultLocked || !controlSeen || appStop || localStop || maintenanceId.length() || remoteSlot != -1 || armedSlot != -1 || !reporting[i] ||
      !canReport(i) || WiFi.status()!=WL_CONNECTED) {
    Serial.println("Cannot start: check Wi-Fi, reporting, calibration, verified stock and fresh averaged readings. Resolve interrupted commands first.");
    return;
  }
  armedSlot=i;
  armedAt=millis();
  Serial.printf("Slot %d: claiming app request. Supervise the gate. Type stop to abort.\n",i+1);
}

void finishRemote(float actual, bool success) {
  if (activeGate != -1) closeAllGates();
  resultGrams = fmaxf(0.0f, actual);
  resultSuccess = success;
  remotePhase = ACKNOWLEDGE;
  lastAck = millis() - 4000UL;
  Serial.printf("Command %s: measured %.2f g, success=%s. Awaiting server acknowledgement.\n",remoteId.c_str(),resultGrams,success?"true":"false");
}

void pulseRemote(float loss) {
  if (abortRequested || WiFi.status()!=WL_CONNECTED || millis()-remoteStart>=REMOTE_LIMIT ||
      pulses>=MAX_STAGES || (targetGrams<=STAGE_MAX_G && pulses>=1) || !stableRemoteWeight(remoteSlot)) {
    finishRemote(loss,false);
    return;
  }
  int permitCode;String permitBody;
  JsonDocument permit;
  if(appStop||localStop||!postDevice(String("/permit/")+remoteId,"{}",permitCode,permitBody)||deserializeJson(permit,permitBody)||!(permit["allow"]|false)||!stableRemoteWeight(remoteSlot)||Serial.available()>0){finishRemote(loss,false);return;}
  // Use remaining measured target, never blindly replay the previous opening.
  const float rate = FLOW_G_PER_SECOND[remoteSlot];
  stageTarget = fminf(fminf(targetGrams-loss, STAGE_MAX_G), rate * (TIMED_MAX_OPEN_MS/1000.0f));
  pulseLength = timedOpeningMs(remoteSlot,stageTarget);
  if (pulseLength == 0 || totalOpenMs + pulseLength > TOTAL_OPEN_LIMIT_MS ||
      currentWeight[remoteSlot] < stageTarget || appStop || localStop || abortRequested ||
      millis()-remoteStart>=REMOTE_LIMIT) { finishRemote(loss,false); return; }
  totalOpenMs += pulseLength;
  Serial.printf("STAGE %d: slot %d, %.2f g remaining, opening for up to %lu ms\n", pulses+1, remoteSlot+1, targetGrams-loss, pulseLength);
  openGate(remoteSlot);
  if (activeGate != remoteSlot) { finishRemote(loss,false); return; }
  pulses++;
  phaseStart = gateOpenTime;
  remotePhase = PULSE_OPEN;
}

void pollRemote() {
  if (armedSlot<0 || faultLocked || appStop || localStop || remoteSlot!=-1) return;
  if(!expectedDispenseId.length()) {armedSlot=-1;return;}
  if (millis()-armedAt>=ARM_LIMIT || WiFi.status()!=WL_CONNECTED) {
    armedSlot=-1;expectedDispenseId=""; Serial.println("Remote arm expired/disconnected."); return;
  }
  if (millis()-lastPoll<2000UL || !canReport(armedSlot)) return;
  lastPoll=millis();
  int i=armedSlot, code;
  String response;
  String claimBody=String("{\"expected_id\":\"")+expectedDispenseId+"\"}";
  if (!postDevice(String("/claim/")+String(i+1),claimBody,code,response)) {
    // A lost response could have claimed a job. Do not retry an ambiguous claim.
    lockForReconciliation("Claim failed or response lost."); return;
  }
  JsonDocument doc;
  if (deserializeJson(doc,response) || !doc.containsKey("command")) {
    lockForReconciliation("Invalid claim response."); return;
  }
  if (doc["blocked"] | false) { lockForReconciliation("Backend has a running command."); return; }
  if (doc["command"].isNull()) { if(expectedDispenseId.length()){armedSlot=-1;expectedDispenseId="";} return; }
  armedSlot=-1; expectedDispenseId="";
  JsonObject c=doc["command"].as<JsonObject>();
  if (c.isNull() || !c["id"].is<unsigned long long>()) { lockForReconciliation("Invalid command ID."); return; }
  char idBuffer[24];
  snprintf(idBuffer,sizeof(idBuffer),"%llu",c["id"].as<unsigned long long>());
  remoteId=idBuffer;
  if (remoteId.length()==0 || remoteId=="0") { lockForReconciliation("Invalid command ID."); return; }
  int slot=c["device_slot"] | 0;
  targetGrams=c["requested_g"] | -1.0f;
  recordedStock=c["current_g"] | -1.0f;
  remoteSlot=i; remoteStart=millis(); abortRequested=false; pulses=0; noFlow=0; previousLoss=0; totalOpenMs=0; stageTarget=0;
  startWeight=currentWeight[i];
  Serial.printf("Claimed request %s: slot %d, %.2f g\n", remoteId.c_str(), i+1, targetGrams);
  if (!isfinite(targetGrams) || targetGrams<TIMED_MIN_G || targetGrams>TIMED_MAX_G ||
      timedOpeningMs(i,fminf(fminf(targetGrams,STAGE_MAX_G),FLOW_G_PER_SECOND[i]*(TIMED_MAX_OPEN_MS/1000.0f)))==0) {
    Serial.println("STAGED: invalid request or flow configuration. No gate opened.");
    finishRemote(0,false); return;
  }
  if (millis()-armedAt>=ARM_LIMIT || Serial.available()>0 || slot!=i+1 || !isfinite(targetGrams) || !isfinite(recordedStock) || targetGrams<TIMED_MIN_G || targetGrams>TIMED_MAX_G ||
      recordedStock<targetGrams || recordedStock>5000 || !canReport(i) ||
      fabsf(startWeight-recordedStock)>5.0f || startWeight<targetGrams) {
    Serial.println("Command refused: wrong slot, invalid target, stale reading or physical/recorded stock mismatch. No gate opened.");
    finishRemote(0,false); return;
  }
  pulseRemote(0);
}

void updateRemote() {
  if (remoteSlot<0) { pollRemote(); return; }
  int i=remoteSlot;
  unsigned long now=millis();
  if (remotePhase==PULSE_OPEN) {
    if (WiFi.status()!=WL_CONNECTED || now-lastSample[i]>2000UL || now-remoteStart>=REMOTE_LIMIT || appStop || localStop || faultLocked) abortRequested=true;
    if (abortRequested || activeGate!=i || now-phaseStart>=pulseLength) {
      bool wasOpen = activeGate==i;
      unsigned long elapsed = millis()-phaseStart;
      if (activeGate!=-1) closeGate(i);
      if (!wasOpen) abortRequested=true;
      Serial.printf("STAGE: %s after %lu ms%s. Settling before measuring.\n", wasOpen?"gate closure commanded":"gate already closed", elapsed, abortRequested?" (aborted)":"");
      phaseStart=millis(); remotePhase=SETTLING;
    }
    return;
  }
  if (remotePhase==SETTLING) {
    if (WiFi.status()!=WL_CONNECTED || now-remoteStart>=REMOTE_LIMIT) abortRequested=true;
    if (!stableRemoteWeight(i)) {
      if (now-phaseStart>=FINAL_SETTLE_LIMIT) lockForReconciliation("No fresh usable post-dispense average; amount unknown.");
      return;
    }
    float loss=startWeight-currentWeight[i];
    if (!isfinite(loss) || loss < -2.0f || loss>recordedStock+0.01f) {
      lockForReconciliation("Unexpected physical weight change. Amount needs independent verification."); return;
    }
    loss=fmaxf(0.0f,loss);
    if (abortRequested) { finishRemote(loss,false); return; }
    const float progress = loss-previousLoss;
    Serial.printf("STAGE %d: measured total %.2f / %.2f g; this stage %.2f g\n", pulses, loss, targetGrams, progress);
    const bool reached = loss>=targetGrams-TARGET_TOLERANCE && loss<=targetGrams+5.0f;
    // Preserve the one-opening test for small portions. Never repeat after a no-flow,
    // reverse-weight or severe over-delivery event. Report the measured total.
    if (reached || targetGrams<=STAGE_MAX_G || targetGrams-loss<TIMED_MIN_G ||
        progress<1.0f || progress>stageTarget+25.0f || loss>targetGrams+5.0f ||
        pulses>=MAX_STAGES || millis()-remoteStart>=REMOTE_LIMIT) {
      finishRemote(loss,reached); return;
    }
    previousLoss=loss;
    pulseRemote(loss); // fresh server permit and settled weight required before each stage
    return;
  }
  if (remotePhase==ACKNOWLEDGE) {
    if (WiFi.status()!=WL_CONNECTED || now-lastAck<4000UL) return;
    lastAck=now;
    String body=String("{\"actual_g\":")+String(resultGrams,2)+",\"success\":"+(resultSuccess?"true":"false")+"}";
    int code; String response;
    if (postDevice(String("/complete/")+remoteId,body,code,response)) {
      Serial.println("Server acknowledged. Waiting for a new app request.");
      remoteSlot=-1; remotePhase=REMOTE_IDLE; remoteId=""; armedSlot=-1;
      resetStability(); return;
    }
    Serial.printf("Completion HTTP %d; gates closed.\n",code);
    if (code>=400 && code<500) lockForReconciliation("Completion rejected; verify stock and reconcile.");
    // For a lost response, retry the SAME measured result. Never move a gate again.
  }
}

// Maintenance commands are delivered once by the authenticated backend.
void maintenanceResult(int i,bool success,const char* detail){
  if(maintenanceId.length() && maintenanceSlot==i && !maintenanceDone){maintenanceDone=true;maintenanceSuccess=success;maintenanceDetail=detail;}
}
void stopLocally(){
  localStop=true; armedSlot=-1; expectedDispenseId=""; approveJogId="";
  abortRequested=true;
  if(activeGate!=-1)closeAllGates();
  if(jogActive){jogActive=false;maintenanceResult(maintenanceSlot,false,"Gate test stopped locally");}
  for(int i=0;i<3;i++)if(mode[i]!=NORMAL){mode[i]=NORMAL;sampleCount[i]=0;maintenanceResult(i,false,"Calibration cancelled locally");}
  if(nutritionMode!=NORMAL)endNutritionJob(false,"Scale calibration stopped locally");
  Serial.println("Local stop latched. Reset through app after acknowledgement or use serial reset.");
}
void updateButton(){
  static bool previousRaw=HIGH,debounced=HIGH,seenRelease=false;
  static unsigned long changed=0;
  bool raw=digitalRead(APPROVE_PIN);
  if(raw!=previousRaw){previousRaw=raw;changed=millis();}
  if(millis()-changed<35)return;
  if(raw==HIGH)seenRelease=true;
  if(raw==debounced)return;
  debounced=raw;
  if(raw!=LOW||!seenRelease)return;
  seenRelease=false;
  if(activeGate!=-1||remoteSlot!=-1||armedSlot!=-1||jogActive){stopLocally();return;}
  // Idle button press has no start/approval effect.
  return;
}
bool anySensorJob(){if(nutritionMode!=NORMAL)return true;for(int i=0;i<3;i++)if(mode[i]!=NORMAL)return true;return false;}
void startMaintenance(JsonObject job){
  maintenanceId=job["id"].as<String>();maintenanceAction=job["action"].as<String>();maintenanceSlot=(job["slot"]|0)-1;
  maintenanceDone=false;maintenanceSuccess=false;maintenanceDetail="";
  int i=maintenanceSlot;
  if(i==3){
    if(maintenanceAction=="tare")startNutritionJob(TARING);
    else if(maintenanceAction=="calibrate")startNutritionJob(CALIBRATING);
    else maintenanceResult(i,false,"Nutrition scale supports tare and calibrate only");
    return;
  }
  if(i<0||i>2||appStop||localStop||faultLocked||remoteSlot!=-1||armedSlot!=-1||activeGate!=-1||anySensorJob()){maintenanceResult(i,false,"Hardware busy or stopped");return;}
  if(maintenanceAction=="pause"){
    reporting[i]=false;verifiedStock[i]=false;stockMismatch[i]=false;
    bool saved=saveCalibration(i);maintenanceResult(i,saved,saved?"Reporting paused and saved":"NVS write failed");return;
  }
  if(maintenanceAction=="resume"){
    if(!canMonitor(i)){maintenanceResult(i,false,"Wait for averaged readings and load at least 5 g");return;}
    enableReporting(i);maintenanceResult(i,reporting[i]&&!faultLocked,"Reporting enabled; first report verifies stock");return;
  }
  if(maintenanceAction=="tare"||maintenanceAction=="calibrate"){
    if(reporting[i]||mode[i]!=NORMAL){maintenanceResult(i,false,"Pause reporting before calibration");return;}
    if(maintenanceAction=="tare")tareContainer(i);else calibrateContainer(i);
    if(mode[i]==NORMAL&&!maintenanceDone)maintenanceResult(i,false,"Operation refused; tare before calibration");return;
  }
  if(maintenanceAction=="jog"){
    bool empty=calibrated[i]&&tared[i]&&monitorCount[i]==MONITOR_BATCHES&&millis()-monitorAt[i]<=4000UL&&millis()-lastSample[i]<=2000UL&&fabsf(monitorWeight[i])<5;
    if(!empty||reporting[i]||WiFi.status()!=WL_CONNECTED){maintenanceResult(i,false,"Gate test needs paused, calibrated empty hopper and app confirmation");return;}
    openGate(i);if(activeGate!=i){maintenanceResult(i,false,"Gate refused");return;}jogAt=millis();jogActive=true;return;
  }
  maintenanceResult(i,false,"Unknown command");
}
void updateControls(){
  unsigned long now=millis();
  if(jogActive&&(now-jogAt>=350UL||WiFi.status()!=WL_CONNECTED||appStop||localStop||activeGate!=maintenanceSlot)){
    bool success=activeGate==maintenanceSlot&&WiFi.status()==WL_CONNECTED&&!appStop&&!localStop;
    if(activeGate!=-1)closeAllGates();jogActive=false;maintenanceResult(maintenanceSlot,success,success?"Gate test pulse finished; verify gate closed":"Gate test aborted");
  }
  if(activeGate!=-1||WiFi.status()!=WL_CONNECTED||now-lastControl<3000UL)return;
  lastControl=now;
  if(maintenanceDone){
    JsonDocument result;result["id"]=maintenanceId;result["success"]=maintenanceSuccess;result["detail"]=maintenanceDetail;
    String body,response;serializeJson(result,body);int code;
    if(postDevice("/hardware-result",body,code,response)||(code>=400&&code<500)){maintenanceId="";maintenanceDone=false;maintenanceSlot=-1;}
    return;
  }
  JsonDocument state;
  state["app_only_dispense"]=true;
  state["max_dispense_g"]=5000;
  state["busy"]=remoteSlot!=-1||armedSlot!=-1||maintenanceId.length()!=0||anySensorJob();
  state["fault"]=faultLocked;state["stop_seen"]=appStop||localStop;
  state["local_stop"]=localStop&&!appStop;state["gate_commanded_closed"]=activeGate==-1;
  if(millis()-previewAt>6000UL)approveJogId="";
  state["approve_jog"]=approveJogId;
  state["pending_dispense_id"]=pendingDispenseId;state["pending_dispense_slot"]=pendingDispenseSlot+1;state["pending_jog_id"]=pendingJogId;
  JsonObject scale=state["nutrition_scale"].to<JsonObject>();
  scale["tared"]=nutritionTared;scale["calibrated"]=nutritionCalibrated;
  scale["sensor_ready"]=nutritionSeen&&millis()-nutritionSampleAt<=2000UL;
  scale["mode"]=nutritionMode==TARING?"Taring":nutritionMode==CALIBRATING?"Calibrating":"Idle";
  if(nutritionFresh())scale["grams"]=nutritionGrams;else scale["grams"]=nullptr;
  JsonArray slots=state["slots"].to<JsonArray>();
  for(int i=0;i<3;i++){
    JsonObject x=slots.add<JsonObject>();x["slot"]=i+1;x["tared"]=tared[i];x["calibrated"]=calibrated[i];x["reporting"]=reporting[i];x["verified"]=verifiedStock[i];x["mismatch"]=stockMismatch[i];
    x["sensor_ready"]=sensorSeen[i]&&millis()-lastSample[i]<=2000UL;
    x["dispense_ready"]=canReport(i)&&reporting[i];
    x["mode"]=mode[i]==TARING?"Taring":mode[i]==CALIBRATING?"Calibrating":"Idle";
    if(monitorCount[i]&&millis()-monitorAt[i]<=4000UL)x["grams"]=monitorWeight[i];else x["grams"]=nullptr;
  }
  String body,response;serializeJson(state,body);int code;JsonDocument reply;
  if(!postDevice("/control",body,code,response)||deserializeJson(reply,response)) {pendingJogId="";pendingDispenseId="";approveJogId="";pendingDispenseSlot=-1;return;}
  controlSeen=true;
  bool stop=reply["stop"]|true;
  if(stop){
    if(!appStop){appStop=true;armedSlot=-1;expectedDispenseId="";abortRequested=true;for(int i=0;i<3;i++)if(mode[i]!=NORMAL){mode[i]=NORMAL;sampleCount[i]=0;maintenanceResult(i,false,"Stopped from app");}}
    if(nutritionMode!=NORMAL)endNutritionJob(false,"Scale calibration stopped from app");
    pendingJogId="";pendingDispenseId="";approveJogId="";pendingDispenseSlot=-1;return;
  }
  if(appStop){appStop=false;localStop=false;} // app explicitly reset the acknowledged stop
  // A physical stop must be latched in backend too (see local_stop handling).
  if(localStop)return;
  if(!reply["job"].isNull()&&!maintenanceId.length())startMaintenance(reply["job"].as<JsonObject>());
  approveJogId="";
  pendingJogId=reply["jog_id"]|"";pendingDispenseId=reply["dispense_id"]|"";pendingDispenseSlot=(reply["dispense_slot"]|0)-1;previewAt=millis();
  if ((reply["app_only_dispense"]|false) && !faultLocked && !appStop && !localStop &&
      !maintenanceId.length() && !anySensorJob() && remoteSlot<0 && armedSlot<0 &&
      pendingDispenseSlot>=0 && pendingDispenseSlot<3 && pendingDispenseId.length() &&
      reporting[pendingDispenseSlot] && canReport(pendingDispenseSlot)) {
    expectedDispenseId=pendingDispenseId;
    armRemote(pendingDispenseSlot);
    if(armedSlot<0)expectedDispenseId="";
  }
}

void handleCommand(String command) {

  command.trim();
  command.toLowerCase();

  if(command=="stop"){stopLocally();return;}
  if(command=="reset" && remoteSlot<0 && !appStop && !faultLocked && activeGate<0){localStop=false;Serial.println("Local stop reset.");return;}
  if((appStop||localStop) && command!="help" && command!="net"){Serial.println("Stop latched: reset in app first.");return;}
  if(maintenanceId.length() && command!="help"){Serial.println("Maintenance active; use stop to abort.");return;}
  if (command == "stop" || command == "off") {
    armedSlot = -1;
    if (remoteSlot != -1) {
      abortRequested = true;
      if (activeGate != -1) closeAllGates();
      disableReporting();
      Serial.println("Remote abort requested; settling/acknowledging measured loss if possible.");
      return;
    }
  }
  if (remoteSlot != -1 && command != "help") {
    Serial.println("Remote dispense active. Use stop to abort; other commands blocked.");
    return;
  }
  if (faultLocked && command != "stop" && command != "off" && command != "help" && command != "net") {
    Serial.println("Fault lock: reconcile in app with hardware isolated, then restart."); return;
  }

  if (command == "stop") {

    closeAllGates();
    disableReporting();
    return;
  }

  if (command == "off") {
    disableReporting();
    return;
  }

  if (command == "net") {
    armedSlot = -1;
    testBackendConnection();
    return;
  }

  if (command == "help") {

    printCommands();
    return;
  }

  if(command=="t4"||command=="c4"){startNutritionJob(command=="t4"?TARING:CALIBRATING);return;}

  if(nutritionMode!=NORMAL){Serial.println("Wait for nutrition scale calibration");return;}
  if (command.length() != 2) {

    Serial.println("Invalid command. Type help.");
    return;
  }

  int i = command.charAt(1) - '1';

  if (i < 0 || i >= NUM_CONTAINERS) {

    Serial.println("Invalid container number!");
    return;
  }

  if (command.charAt(0) != 'r') armedSlot = -1;

  switch (command.charAt(0)) {

    case 'r':
      Serial.println("Use Dispense in the app. No serial approval required.");
      break;

    case 't':
      tareContainer(i);
      break;

    case 'c':
      calibrateContainer(i);
      break;

    case 'w':
      enableReporting(i);
      break;

    case 'o':
      openGate(i);
      break;

    case 's':
      closeGate(i);
      break;

    default:
      Serial.println("Unknown command.");
      break;
  }
}

// ========================================
// READ SERIAL INPUT
// ========================================

void readSerialCommands() {

  while (Serial.available()) {

    char ch = Serial.read();

    if (ch == '\n' || ch == '\r') {

      if (serialCommand.length() > 0) {

        handleCommand(serialCommand);

        serialCommand = "";
      }

    } else {

      if (serialCommand.length() < 32) {

        serialCommand += ch;

      } else {

        serialCommand = "";
      }
    }
  }
}

// ========================================
// DISPLAY ALL WEIGHTS
// ========================================

void displayWeights() {

  if (millis() - lastPrint < 1500) {
    return;
  }

  lastPrint = millis();

  Serial.println("------------------------------");

  for (int i = 0; i < NUM_CONTAINERS; i++) {

    Serial.print("Container ");
    Serial.print(i + 1);
    Serial.print(": ");

    if (!sensorSeen[i] ||
        millis() - lastSample[i] > 2000) {

      Serial.print("HX711 NOT READY");

    } else if (mode[i] == TARING) {

      Serial.print("Taring...");

    } else if (mode[i] == CALIBRATING) {

      Serial.print("Calibrating...");

    } else if (!tared[i]) {

      Serial.print("Not tared");

    } else if (!calibrated[i]) {

      Serial.print("Not calibrated");

    } else if (activeGate != -1 || millis() - lastGateMotion < SETTLE_MS) {
      Serial.print("Settling...");
    } else if (!monitorCount[i] || millis() - monitorAt[i] > 4000UL) {
      Serial.print("Measuring...");
    } else {
      Serial.printf("%.1f g | AVG | %d/%d batches | spread %.1f g",
        monitorWeight[i], monitorCount[i], MONITOR_BATCHES, batchSpread[i]);
    }

    Serial.print(" | Gate: ");

    if (activeGate == i) {

      Serial.println("OPEN");

    } else {

      Serial.println("CLOSED");
    }
  }

  Serial.println("------------------------------");
}

// ========================================
// MAIN LOOP
// ========================================

// Environmental sensing is optional and must never delay an open gate or
// change weight calibration, inventory or dispensing readiness.
void updateEnvironment() {
  const unsigned long now = millis();
  if (now - lastEnvironmentAttempt < ENVIRONMENT_SYNC_MS ||
      activeGate != -1 || remoteSlot != -1 || armedSlot != -1 ||
      jogActive || maintenanceId.length() || anySensorJob() ||
      pendingDispenseId.length() || pendingJogId.length() ||
      WiFi.status() != WL_CONNECTED || !controlSeen ||
      now - lastUpload < 2000UL) return;
  lastEnvironmentAttempt = now;
  const float humidity = dht.readHumidity();
  const float temperature = dht.readTemperature(); // Celsius
  if (!isfinite(temperature) || !isfinite(humidity) ||
      temperature < 0.0f || temperature > 50.0f ||
      humidity < 0.0f || humidity > 100.0f) {
    Serial.println("DHT11: invalid reading; check wiring. No environment upload.");
    return;
  }
  JsonDocument reading;
  reading["temperature"] = temperature;
  reading["humidity"] = humidity;
  String body, response;
  serializeJson(reading, body);
  int code;
  bool ok = postDevice("/environment", body, code, response);
  Serial.printf("DHT11 | %.1f C | %.1f %% RH | HTTP %d%s\n",
      temperature, humidity, code, ok ? "" : " (not uploaded)");
}

void loop() {

  readSerialCommands();
  updateButton();
  checkGateTimeout();

  updateWiFi();

  updateLoadCells();
  updateNutritionScale();

  displayWeights();

  updateControls();
  updateRemote();
  uploadLiveWeights();
  updateEnvironment();

  delay(2);
}
