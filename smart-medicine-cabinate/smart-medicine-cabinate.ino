#include <WiFi.h>
#include <Wire.h>
#include <ESP32Servo.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ThreeWire.h>
#include <RtcDS1302.h>
#include <Firebase_ESP_Client.h>
#include <time.h>

// =====================================================
// SMART MEDICINE CABINET - ESP32
// =====================================================

// ===================== WIFI ==========================
// ใส่ Wi-Fi ของคุณเอง
const char* WIFI_SSID_1 = "ArmKodWai";
const char* WIFI_PASSWORD_1 = "0834764734Arm";

const char* WIFI_SSID_2 = "PSRU Next WiFi";
const char* WIFI_PASSWORD_2 = "";

const char* WIFI_SSID_3 = "Ruttana porn_2.4G";
const char* WIFI_PASSWORD_3 = "Ruttanaporn097";

// ==================== FIREBASE =======================
// ใส่ค่าของ Firebase เดิมของคุณ
#define API_KEY      "AIzaSyBUOUDJaobn-WYzFa_m0aaK32WjTx-6Rvg"
#define DATABASE_URL "https://smart-medicine-cabinet-e7c26-default-rtdb.asia-southeast1.firebasedatabase.app/"

// ====================== PIN ==========================
// OLED
#define SDA_PIN       21
#define SCL_PIN       22

// RTC DS1302
#define RTC_CLK       18
#define RTC_DAT       19
#define RTC_RST       23

// Servo / Reed / Buzzer
#define SERVO_PIN     26
#define REED_PIN      27
#define BUZZER_PIN    25

// Buzzer เป็น Low Level Trigger
#define BUZZER_ON     LOW
#define BUZZER_OFF    HIGH

// ===================== SERVO =========================
const int LOCK_ANGLE = 90;
const int UNLOCK_ANGLE = 20;

Servo lockServo;

bool isLocked = true;
String lastLockCommand = "";

// ====================== OLED =========================
Adafruit_SSD1306 display(128, 64, &Wire, -1);
bool oledReady = false;

// ======================= RTC =========================
ThreeWire rtcWire(RTC_DAT, RTC_CLK, RTC_RST);
RtcDS1302<ThreeWire> rtc(rtcWire);

bool rtcReady = false;

// ==================== FIREBASE =======================
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

bool firebaseOK = false;

const String BASE = "/smartMedicineCabinet";
const String DEVICE = BASE + "/device/cabinet01";
const String COMMAND = BASE + "/commands/cabinet01";
const int MAX_SCHEDULES = 10;
String scheduleMedicine[MAX_SCHEDULES];
String scheduleTime[MAX_SCHEDULES];
bool scheduleEnabledList[MAX_SCHEDULES];

// ===================== STATUS ========================
String medicineName = "Vitamin C";
String medicineTime = "12:00";

bool doorOpen = false;
bool lastDoorOpen = false;
bool medicineAlarm = false;

String lastAlarmDate = "";
String lastAlarmTime = "";

unsigned long lastCommandRead = 0;
unsigned long lastScheduleRead = 0;
unsigned long lastHeartbeat = 0;

// =================== PROTOTYPES ======================
void connectWiFi();
void setupFirebase();

void readLockCommand();
void readSchedule();

void moveServo(int angle);
void lockCabinet();
void unlockCabinet();

void checkDoor();

void checkMedicineTime();
void startMedicineAlarm();
void medicineTaken();

void saveHistory(String status, String eventTime);

void showStatus();

String nowText();
String currentDateText();
String currentTimeText();
String twoDigit(int n);

// =====================================================
// SETUP
// =====================================================
void setup() {
  Serial.begin(115200);

  pinMode(REED_PIN, INPUT_PULLUP);

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, BUZZER_OFF);

  // ทดสอบ Buzzer ตอนเปิดเครื่อง 0.2 วินาที
  digitalWrite(BUZZER_PIN, BUZZER_ON);
  delay(200);
  digitalWrite(BUZZER_PIN, BUZZER_OFF);

  // ---------------- OLED ----------------
  Wire.begin(SDA_PIN, SCL_PIN);

  oledReady = display.begin(SSD1306_SWITCHCAPVCC, 0x3C);

  if (!oledReady) {
    oledReady = display.begin(SSD1306_SWITCHCAPVCC, 0x3D);
  }

  // ---------------- RTC -----------------
  rtc.Begin();

  if (rtc.GetIsWriteProtected()) {
    rtc.SetIsWriteProtected(false);
  }

  if (!rtc.GetIsRunning()) {
    rtc.SetIsRunning(true);
  }

  if (!rtc.IsDateTimeValid()) {
    rtc.SetDateTime(RtcDateTime(__DATE__, __TIME__));
  }

  rtcReady = rtc.IsDateTimeValid();

  // --------------- Servo ----------------
  // หมุนไปตำแหน่ง LOCK แล้ว detach
  moveServo(LOCK_ANGLE);
  isLocked = true;

  // --------------- WiFi -----------------
  connectWiFi();

  if (WiFi.status() == WL_CONNECTED) {
    setupFirebase();
  }

  // ------------ Door Status -------------
  lastDoorOpen = digitalRead(REED_PIN);
  doorOpen = lastDoorOpen;

  if (firebaseOK) {

    // บอร์ดออนไลน์แล้ว -> ให้เว็บขึ้น Connected ทันที
    Firebase.RTDB.setBool(
      &fbdo,
      DEVICE + "/online",
      true
    );

    time_t epochNow = time(nullptr);

    if (epochNow > 1700000000) {
      Firebase.RTDB.setInt(
        &fbdo,
        DEVICE + "/lastSeenEpoch",
        (int)epochNow
      );
    }

    Firebase.RTDB.setString(
      &fbdo,
      DEVICE + "/lastSeen",
      nowText()
    );

    Serial.println("DEVICE ONLINE -> WEB CONNECTED");

    readSchedule();
    readLockCommand();
  }

  showStatus();
}

// =====================================================
// LOOP
// =====================================================
void loop() {
  checkDoor();
  checkMedicineTime();

  if (firebaseOK && Firebase.ready()) {

    unsigned long now = millis();

    // อ่านคำสั่ง LOCK / UNLOCK ทุก 1 วินาที
    if (now - lastCommandRead >= 1000) {
      lastCommandRead = now;
      readLockCommand();
    }

    // อ่านตารางยาใหม่ทุก 10 วินาที
    if (now - lastScheduleRead >= 10000) {
      lastScheduleRead = now;
      readSchedule();
    }

    // Heartbeat ทุก 10 วินาที
    if (now - lastHeartbeat >= 10000) {
      lastHeartbeat = now;

      Firebase.RTDB.setBool(
        &fbdo,
        DEVICE + "/online",
        true
      );

      time_t epochNow = time(nullptr);

      if (epochNow > 1700000000) {
        Firebase.RTDB.setInt(
          &fbdo,
          DEVICE + "/lastSeenEpoch",
          (int)epochNow
        );
      }

      Firebase.RTDB.setString(
        &fbdo,
        DEVICE + "/lastSeen",
        nowText()
      );
    }
  }

  delay(50);
}

// =====================================================
// WIFI
// =====================================================
void connectWiFi() {

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  // ---------- WiFi 1 ----------
  Serial.print("Connecting WiFi: ");
  Serial.println(WIFI_SSID_3);

  WiFi.begin(WIFI_SSID_3, WIFI_PASSWORD_3);

  unsigned long start = millis();

  while (
    WiFi.status() != WL_CONNECTED &&
    millis() - start < 12000
  ) {
    delay(300);
    Serial.print(".");
  }

  Serial.println();

  // ---------- WiFi 2 ----------
  if (WiFi.status() != WL_CONNECTED) {

    WiFi.disconnect(false, false);
    delay(500);

    Serial.print("Connecting WiFi: ");
    Serial.println(WIFI_SSID_1);

    WiFi.begin(WIFI_SSID_1, WIFI_PASSWORD_1);

    start = millis();

    while (
      WiFi.status() != WL_CONNECTED &&
      millis() - start < 12000
    ) {
      delay(300);
      Serial.print(".");
    }

    Serial.println();
  }

  // ---------- WiFi 3 ----------
  if (WiFi.status() != WL_CONNECTED) {

    WiFi.disconnect(false, false);
    delay(500);

    Serial.print("Connecting WiFi: ");
    Serial.println(WIFI_SSID_2);

    WiFi.begin(WIFI_SSID_2, WIFI_PASSWORD_2);

    start = millis();

    while (
      WiFi.status() != WL_CONNECTED &&
      millis() - start < 12000
    ) {
      delay(300);
      Serial.print(".");
    }

    Serial.println();
  }

  if (WiFi.status() == WL_CONNECTED) {

    Serial.println("WiFi CONNECTED");
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());

    // เวลาไทย UTC+7 สำหรับตรวจเวลาตารางยา
    configTime(7 * 3600, 0, "pool.ntp.org", "time.google.com");

    struct tm timeInfo;
    if (getLocalTime(&timeInfo, 8000)) {
      Serial.println("NTP TIME OK");
    } else {
      Serial.println("NTP TIME FAIL -> use RTC");
    }

  } else {

    Serial.println("WiFi FAIL");
  }
}

// =====================================================
// FIREBASE
// =====================================================
void setupFirebase() {

  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;

  if (!Firebase.signUp(
        &config,
        &auth,
        "",
        ""
      )) {

    Serial.println("Firebase SignUp FAIL");
    return;
  }

  Firebase.begin(
    &config,
    &auth
  );

  Firebase.reconnectWiFi(true);

  unsigned long start = millis();

  while (
    !Firebase.ready() &&
    millis() - start < 15000
  ) {
    delay(100);
  }

  firebaseOK = Firebase.ready();

  if (firebaseOK) {
    Serial.println("Firebase OK");
  } else {
    Serial.println("Firebase FAIL");
  }
}

// =====================================================
// FIREBASE LOCK COMMAND
// =====================================================
void readLockCommand() {

  if (!Firebase.RTDB.getString(
        &fbdo,
        COMMAND + "/lock"
      )) {
    return;
  }

  String cmd = fbdo.stringData();

  cmd.trim();
  cmd.toUpperCase();

  // ถ้าคำสั่งเดิม ไม่ต้องทำซ้ำ
  if (cmd == lastLockCommand) {
    return;
  }

  lastLockCommand = cmd;

  Serial.print("Firebase LOCK command = ");
  Serial.println(cmd);

  Serial.print("Free heap = ");
  Serial.println(ESP.getFreeHeap());

  if (cmd == "LOCK") {
    lockCabinet();
  }

  else if (cmd == "UNLOCK") {
    unlockCabinet();
  }
}

// =====================================================
// SERVO
// =====================================================

// attach -> หมุน -> detach
void moveServo(int angle) {

  lockServo.setPeriodHertz(50);

  lockServo.attach(
    SERVO_PIN,
    500,
    2400
  );

  lockServo.write(angle);

  delay(700);

  lockServo.detach();
}

void lockCabinet() {

  // ถ้าล็อกอยู่แล้ว ไม่หมุนซ้ำ
  if (isLocked) {
    return;
  }

  moveServo(LOCK_ANGLE);

  isLocked = true;

  if (firebaseOK) {
    Firebase.RTDB.setString(
      &fbdo,
      DEVICE + "/lockStatus",
      "LOCKED"
    );
  }

  showStatus();
}

void unlockCabinet() {

  // ถ้าปลดล็อกอยู่แล้ว ไม่หมุนซ้ำ
  if (!isLocked) {
    return;
  }

  moveServo(UNLOCK_ANGLE);

  isLocked = false;

  if (firebaseOK) {
    Firebase.RTDB.setString(
      &fbdo,
      DEVICE + "/lockStatus",
      "UNLOCKED"
    );
  }

  showStatus();
}

// =====================================================
// REED SWITCH
// =====================================================
void checkDoor() {

  doorOpen = digitalRead(REED_PIN);

  if (doorOpen == lastDoorOpen) {
    return;
  }

  delay(30);

  doorOpen = digitalRead(REED_PIN);

  if (doorOpen == lastDoorOpen) {
    return;
  }

  lastDoorOpen = doorOpen;

  if (firebaseOK) {

    Firebase.RTDB.setString(
      &fbdo,
      DEVICE + "/doorStatus",
      doorOpen ? "OPEN" : "CLOSED"
    );
  }

  // เปิดประตูหลังมี Alarm
  if (doorOpen) {

    if (firebaseOK && rtcReady) {

      Firebase.RTDB.setString(
        &fbdo,
        DEVICE + "/lastOpened",
        nowText()
      );
    }

    if (medicineAlarm) {
      medicineTaken();
    }
  }

  showStatus();
}

// =====================================================
// SCHEDULE
// =====================================================
void readSchedule() {

  Serial.println("----- READ SCHEDULES -----");

  for (int i = 0; i < MAX_SCHEDULES; i++) {

    char id[12];
    sprintf(id, "schedule%03d", i + 1);

    String path = BASE + "/schedules/" + String(id);

    scheduleMedicine[i] = "";
    scheduleTime[i] = "";
    scheduleEnabledList[i] = false;

    if (Firebase.RTDB.getString(
          &fbdo,
          path + "/medicine"
        )) {
      scheduleMedicine[i] = fbdo.stringData();
    }

    if (Firebase.RTDB.getString(
          &fbdo,
          path + "/time"
        )) {
      scheduleTime[i] = fbdo.stringData();
    }

    if (Firebase.RTDB.getBool(
          &fbdo,
          path + "/enabled"
        )) {
      scheduleEnabledList[i] = fbdo.boolData();
    }

    if (
      scheduleEnabledList[i] &&
      scheduleTime[i].length() == 5
    ) {
      Serial.print(id);
      Serial.print(" | ");
      Serial.print(scheduleTime[i]);
      Serial.print(" | ");
      Serial.println(scheduleMedicine[i]);
    }
  }

  showStatus();
}

// =====================================================
// CHECK MEDICINE TIME
// =====================================================
void checkMedicineTime() {

  String currentTime = currentTimeText();
  String currentDate = currentDateText();

  if (
    currentTime == "" ||
    currentDate == ""
  ) {
    return;
  }

  for (int i = 0; i < MAX_SCHEDULES; i++) {

    if (!scheduleEnabledList[i]) {
      continue;
    }

    if (scheduleTime[i] != currentTime) {
      continue;
    }

    // ป้องกันเสียงซ้ำในนาทีเดียวกัน
    if (
      currentDate == lastAlarmDate &&
      currentTime == lastAlarmTime
    ) {
      return;
    }

    medicineName = scheduleMedicine[i];
    medicineTime = scheduleTime[i];

    lastAlarmDate = currentDate;
    lastAlarmTime = currentTime;

    Serial.print("ALARM MATCH -> ");
    Serial.print(medicineTime);
    Serial.print(" | ");
    Serial.println(medicineName);

    startMedicineAlarm();
    return;
  }
}

// =====================================================
// MEDICINE ALARM
// =====================================================
void startMedicineAlarm() {

  medicineAlarm = true;

  // Buzzer LOW = ON
  digitalWrite(
    BUZZER_PIN,
    BUZZER_ON
  );

  // ถึงเวลา -> ปลดล็อก
  unlockCabinet();

  if (firebaseOK) {

    Firebase.RTDB.setString(
      &fbdo,
      DEVICE + "/doseStatus",
      "WAITING"
    );

    saveHistory(
      "ALERT",
      rtcReady ? nowText() : "-"
    );
  }

  // OLED แสดงแจ้งเตือน
  if (oledReady) {

    display.clearDisplay();

    display.setTextColor(
      SSD1306_WHITE
    );

    display.setTextSize(1);

    display.setCursor(
      0,
      5
    );

    display.println(
      "MEDICINE TIME"
    );

    display.println(
      medicineName
    );

    display.print(
      "Time: "
    );

    display.println(
      medicineTime
    );

    display.display();
  }
}

// =====================================================
// MEDICINE TAKEN
// =====================================================
void medicineTaken() {

  medicineAlarm = false;

  // หยุดเสียง
  digitalWrite(
    BUZZER_PIN,
    BUZZER_OFF
  );

  String taken =
    rtcReady
    ? nowText()
    : "-";

  if (firebaseOK) {

    Firebase.RTDB.setString(
      &fbdo,
      DEVICE + "/doseStatus",
      "TAKEN"
    );

    Firebase.RTDB.setString(
      &fbdo,
      DEVICE + "/takenTime",
      taken
    );

    saveHistory(
      "TAKEN",
      taken
    );
  }

  showStatus();
}

// =====================================================
// HISTORY
// =====================================================
void saveHistory(
  String status,
  String eventTime
) {

  if (!rtcReady || !firebaseOK) {
    return;
  }

  RtcDateTime t =
    rtc.GetDateTime();

  String id =
    String(t.Year()) +
    twoDigit(t.Month()) +
    twoDigit(t.Day()) +
    "_" +
    twoDigit(t.Hour()) +
    twoDigit(t.Minute()) +
    twoDigit(t.Second());

  FirebaseJson json;

  json.set(
    "medicine",
    medicineName
  );

  json.set(
    "scheduledTime",
    medicineTime
  );

  json.set(
    "eventTime",
    eventTime
  );

  json.set(
    "status",
    status
  );

  Firebase.RTDB.setJSON(
    &fbdo,
    BASE + "/history/" + id,
    &json
  );
}

// =====================================================
// OLED STATUS
// =====================================================
void showStatus() {

  if (!oledReady) {
    return;
  }

  display.clearDisplay();

  display.setTextColor(
    SSD1306_WHITE
  );

  display.setTextSize(1);

  display.setCursor(
    0,
    0
  );

  display.println(
    "Smart Medicine"
  );

  display.print(
    "Next: "
  );

  display.println(
    medicineTime
  );

  display.print(
    "Lock: "
  );

  display.println(
    isLocked
    ? "LOCKED"
    : "UNLOCK"
  );

  display.print(
    "Door: "
  );

  display.println(
    doorOpen
    ? "OPEN"
    : "CLOSED"
  );

  display.display();
}

// =====================================================
// TIME
// =====================================================
String currentTimeText() {

  // ใช้ NTP ก่อน เพราะตรงกับเวลาบนเว็บ
  struct tm timeInfo;

  if (getLocalTime(&timeInfo, 50)) {
    return
      twoDigit(timeInfo.tm_hour) +
      ":" +
      twoDigit(timeInfo.tm_min);
  }

  // ถ้าไม่มี Internet ให้ใช้ RTC
  if (rtcReady) {
    RtcDateTime t = rtc.GetDateTime();

    return
      twoDigit(t.Hour()) +
      ":" +
      twoDigit(t.Minute());
  }

  return "";
}

String currentDateText() {

  struct tm timeInfo;

  if (getLocalTime(&timeInfo, 50)) {
    return
      String(timeInfo.tm_year + 1900) +
      "-" +
      twoDigit(timeInfo.tm_mon + 1) +
      "-" +
      twoDigit(timeInfo.tm_mday);
  }

  if (rtcReady) {
    RtcDateTime t = rtc.GetDateTime();

    return
      String(t.Year()) +
      "-" +
      twoDigit(t.Month()) +
      "-" +
      twoDigit(t.Day());
  }

  return "";
}

String nowText() {

  String d = currentDateText();
  String t = currentTimeText();

  if (d == "" || t == "") {
    return "-";
  }

  // เติมวินาทีจาก NTP ถ้ามี
  struct tm timeInfo;

  if (getLocalTime(&timeInfo, 50)) {
    return
      d +
      " " +
      t +
      ":" +
      twoDigit(timeInfo.tm_sec);
  }

  if (rtcReady) {
    RtcDateTime r = rtc.GetDateTime();

    return
      d +
      " " +
      t +
      ":" +
      twoDigit(r.Second());
  }

  return d + " " + t;
}

String twoDigit(int n) {

  if (n < 10) {
    return "0" + String(n);
  }

  return String(n);
}
