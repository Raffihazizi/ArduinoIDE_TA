#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// ====== WiFi Configuration ======
const char* ssid = "raffi";
const char* password = "raffi12345";

// ====== API Endpoints ======
const char* urlAir            = "http://34.226.111.196:3000/api/air";
const char* urlJernih         = "http://34.226.111.196:3000/api/jernihair";
const char* urlPompa          = "http://34.226.111.196:3000/api/pompa/status";
const char* urlStatusTerbaru  = "http://34.226.111.196:3000/api/pompa/status-terbaru";
const char* urlModePompa      = "http://34.226.111.196:3000/api/pompa/mode";

// ====== Pin Configuration ======
#define TRIG_PIN       33 
#define ECHO_PIN       32
#define TURBIDITY_PIN  35
#define RELAY_POMPA1   27
#define RELAY_POMPA2   25
#define RELAY_POMPA3   26

// ====== KONFIGURASI TANGKI ======
#define TINGGI_TANGKI_TOTAL  30  // *** SESUAIKAN DENGAN TINGGI TANGKI ANDA (cm) ***
#define OFFSET_SENSOR        2   // Jarak minimum sensor ke permukaan (cm) - untuk kalibrasi

// ====== Status Pompa ======
bool pompa1Aktif = false;
bool pompa2Aktif = false;
bool pompa3Aktif = false;
String modePompa = "otomatis"; // default

// ====== Status Pompa Sebelumnya (untuk debouncing) ======
bool lastPompa1 = false; //menyimpan status terakhir dari masing-masing pompa
bool lastPompa2 = false;
bool lastPompa3 = false;

// ====== Threshold Turbidity Sensor ======
#define TURBIDITY_LOW   1150 // air kotor
#define TURBIDITY_HIGH  1500 // air bersih
// hasil tidak jelas di 1151-1499

// ====== Fungsi Kontrol Relay dengan Triple Write ======
void setRelay(int pin, bool status, bool &lastStatus, String namaRelay) { // mengatur pompa lebih stabil
  if (status != lastStatus) {
    Serial.println("!! Mengubah " + namaRelay + " ke " + (status ? "HIDUP" : "MATI"));
    
    if (status) {
  // MENGHIDUPKAN RELAY - Force ON
  digitalWrite(pin, HIGH);
  delay(200);
  
  pinMode(pin, INPUT);       // Jadikan input (floating)
  delay(50);
  
  pinMode(pin, OUTPUT);      // Kembali jadi output
  digitalWrite(pin, LOW);    // Langsung LOW
  delay(100);
  
  digitalWrite(pin, LOW);    // Pastikan LOW
  delay(50);
} else {
      // MEMATIKAN RELAY
      digitalWrite(pin, HIGH);
      delay(50);
    }
    
    lastStatus = status;
  }
}

// ------------------ SETUP ------------------
void setup() {
  Serial.begin(115200);

  Serial.println("====================================");
  Serial.println("   SISTEM MONITOR & KONTROL POMPA   ");
  Serial.println("====================================");
  Serial.println("KONFIGURASI TANGKI:");
  Serial.printf("Tinggi Total Tangki: %d cm\n", TINGGI_TANGKI_TOTAL);
  Serial.printf("Offset Sensor      : %d cm\n", OFFSET_SENSOR);
  Serial.println("====================================");

  // Setup pin dengan urutan yang benar
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(RELAY_POMPA1, OUTPUT);
  pinMode(RELAY_POMPA2, OUTPUT);
  pinMode(RELAY_POMPA3, OUTPUT);
  
  // PENTING: Delay setelah pinMode untuk stabilisasi ESP32
  delay(200);

  // Matikan semua pompa saat awal dengan delay antar relay
  Serial.println(" Inisialisasi relay...");
  digitalWrite(RELAY_POMPA1, HIGH);
  delay(100);
  digitalWrite(RELAY_POMPA2, HIGH);
  delay(100);
  digitalWrite(RELAY_POMPA3, HIGH);
  delay(100);
  
  // Inisialisasi status sebelumnya
  lastPompa1 = false;
  lastPompa2 = false;
  lastPompa3 = false;
  
  Serial.println("!!! Setup relay selesai");

  // Koneksi WiFi
  WiFi.begin(ssid, password);
  Serial.print("Menghubungkan ke WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(1000);
    Serial.print(".");
  }
  Serial.println("\n!!! WiFi Terhubung!");
  Serial.println("IP Address : " + WiFi.localIP().toString());
}

// ------------------ SENSOR ------------------
long readUltrasonicDistance() {
  // Bersihkan pin dulu
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(10); // kegunaan untuk menstabilkan pin
  
  // Kirim trigger
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW); // sensor mengirim 8 burst gelombang
  
  // Baca dengan timeout eksplisit
  long duration = pulseIn(ECHO_PIN, HIGH, 30000); // 30ms timeout
  
  // Validasi hasil
  if (duration == 0 || duration < 100 || duration > 20000) { //tidak ada echo | terlalu dekat | objek terlalu jauh
    Serial.println("ERROR: Pembacaan ultrasonic tidak valid!");
    return -1; // Return error value
  }
  
  return duration * 0.034 / 2;
}

// ====== FUNGSI KONVERSI TINGGI AIR ======
float hitungTinggiAir(long jarakSensor) {
  if (jarakSensor <= 0) {
    return -1; // Error value
  }
  
  // Konversi: Tinggi Air = Tinggi Total Tangki - Jarak Sensor ke Permukaan - Offset
  float tinggiAir = TINGGI_TANGKI_TOTAL - jarakSensor - OFFSET_SENSOR;
  
  // Validasi hasil
  if (tinggiAir < 0) {
    tinggiAir = 0; // Tangki kosong
  }
  if (tinggiAir > TINGGI_TANGKI_TOTAL) {
    tinggiAir = TINGGI_TANGKI_TOTAL; // Tangki penuh (tidak mungkin lebih dari tinggi tangki)
  }
  
  return tinggiAir;
}

float hitungPersentaseAir(float tinggiAir) {
  if (tinggiAir <= 0) {
    return 0;
  }
  return (tinggiAir / TINGGI_TANGKI_TOTAL) * 100;
}

int readTurbidity() {
  long total = 0;
  const int samples = 10;   // jumlah sampel atau pembacaan di lakukan 10 kali
  for (int i = 0; i < samples; i++) {
    total += analogRead(TURBIDITY_PIN); 
    delay(5);
  }
  return total / samples;
}

// ------------------ KIRIM DATA ------------------
void kirimDataAir(float tinggiAir) {
  HTTPClient http;
  http.begin(urlAir);
  http.addHeader("Content-Type", "application/json");

  float persentase = hitungPersentaseAir(tinggiAir);
  String banyak_air;
  
  // Klasifikasi berdasarkan tinggi air sebenarnya
  if (persentase >= 80) {
    banyak_air = "Penuh";
  } else if (persentase >= 40) {
    banyak_air = "Sedang";
  } else {
    banyak_air = "Habis";
  }

  String jsonData = "{\"tinggi_air\":" + String(tinggiAir, 2) +
                    ",\"persentase_air\":" + String(persentase, 1) +
                    ",\"banyak_air\":\"" + banyak_air + "\"}";

  int res = http.POST(jsonData);
  Serial.print("Response /air: ");
  Serial.println(res);
  http.end();
}

void kirimDataJernih(int turbidity) {
  HTTPClient http;
  http.begin(urlJernih);
  http.addHeader("Content-Type", "application/json");

  String kejernihan;
  if (turbidity < TURBIDITY_LOW) { //#define TURBIDITY_LOW   1150
    kejernihan = "Air Kotor";
  } else if (turbidity > TURBIDITY_HIGH) { //#define TURBIDITY_HIGH  1500
    kejernihan = "Air Bersih";
  } else {
    kejernihan = "Tidak Jelas";
  }

  String jsonData = "{\"kejernihan_air\":\"" + kejernihan + "\"}";

  int res = http.POST(jsonData);
  Serial.print("Response /jernihair: ");
  Serial.println(res);
  http.end();
}

void kirimStatusPompa(int pompa_id, bool aktif) {
  HTTPClient http;
  http.begin(urlPompa);
  http.addHeader("Content-Type", "application/json");

  String statusText = aktif ? "hidup" : "mati";
  String jsonData = "{\"pompa_id\":" + String(pompa_id) +
                    ",\"status\":\"" + statusText + "\"}";

  int res = http.POST(jsonData);
  Serial.print("Pompa ");
  Serial.print(pompa_id);
  Serial.print(" status terkirim: ");
  Serial.println(statusText);
  Serial.print("Response: ");
  Serial.println(res);
  http.end();
}

// ------------------ AMBIL DATA ------------------
void ambilStatusDariServer() {
  HTTPClient http;
  http.begin(urlStatusTerbaru);
  int httpCode = http.GET();

  if (httpCode == 200) {
    String payload = http.getString();

    StaticJsonDocument<512> doc;
    DeserializationError error = deserializeJson(doc, payload);

    if (!error) {
      for (JsonObject pump : doc.as<JsonArray>()) {
        int id = pump["pompa_id"] | 0;
        const char* status = pump["status"] | "";
        bool aktif = (strcmp(status, "hidup") == 0);

        if (id == 1) {
          pompa1Aktif = aktif;
        }
        if (id == 2) {
          pompa2Aktif = aktif;
        }
        if (id == 3) {
          pompa3Aktif = aktif;
        }
      }
    }
  }
  http.end();
}

void ambilModeDariServer() {
  HTTPClient http;
  http.begin(urlModePompa);
  int httpCode = http.GET();

  if (httpCode == 200) {
    String payload = http.getString();
    Serial.println("Data mode pompa: " + payload);

    StaticJsonDocument<200> doc;
    DeserializationError error = deserializeJson(doc, payload);

    if (!error) {
      modePompa = doc["mode"].as<String>();
      Serial.println("Mode pompa sekarang: " + modePompa);
    } else {
      Serial.println("Gagal parsing JSON mode");
    }
  } else {
    Serial.println("Gagal ambil mode pompa dari server");
  }
  http.end();
}

// ------------------ LOOP ------------------
void loop() {
  
  ambilModeDariServer(); // Ambil mode dulu

  long rawJarakSensor = readUltrasonicDistance();
  int turbidity = readTurbidity();

  // === FILTER PEMBACAAN ULTRASONIC ===
  static long lastValidJarak = 15; // Default: jarak sensor ke permukaan 15cm
  static int errorCount = 0;
  
  long jarakSensor;
  if (rawJarakSensor <= 0 || rawJarakSensor > 400) { // Error atau di luar jangkauan
    errorCount++;
    jarakSensor = lastValidJarak; // Gunakan nilai terakhir yang valid
    Serial.println("WARNING: Ultrasonic error ke-" + String(errorCount) + ", gunakan nilai terakhir: " + String(jarakSensor) + " cm");
    
    // Reset error count setelah beberapa kali berturut-turut
    if (errorCount > 10) {
      errorCount = 0;
      lastValidJarak = 15; // Reset ke default
    }
  } else {
    // Pembacaan valid
    jarakSensor = rawJarakSensor;
    lastValidJarak = jarakSensor;
    errorCount = 0; // Reset counter error
  }

  // === KONVERSI KE TINGGI AIR SEBENARNYA ===
  float tinggiAir = hitungTinggiAir(jarakSensor);
  float persentaseAir = hitungPersentaseAir(tinggiAir);

  Serial.println("====================================");
  Serial.printf("MODE POMPA    : %s\n", modePompa.c_str());
  Serial.println("=== DATA SENSOR ===");
  Serial.print("Jarak Sensor  : ");
  Serial.print(jarakSensor);
  Serial.println(" cm (sensor ke permukaan)");
  
  Serial.print("Tinggi Air    : ");
  Serial.print(tinggiAir);
  Serial.print(" cm (");
  Serial.print(persentaseAir);
  Serial.println("%)");
  
  if (rawJarakSensor != jarakSensor) {
    Serial.print("(Raw reading  : ");
    Serial.print(rawJarakSensor);
    Serial.println(" cm - FILTERED)");
  }
  Serial.printf("Turbidity     : %d\n", turbidity);

  if (modePompa == "otomatis") {
    // === Pompa 1 otomatis berdasarkan persentase air ===
    bool newPompa1Status = (persentaseAir < 80); // hidup kalau air kurang dari 80%

    // === Logika Pompa 2 & 3 berdasarkan kondisi tangki dan turbidity ===
    bool newPompa2Status = pompa2Aktif; 
    bool newPompa3Status = pompa3Aktif;
    
    if (persentaseAir >= 80) {
      // TANGKI PENUH (>=80%) - Matikan pompa sumber air (1) dan pompa air bersih (3)
      newPompa1Status = false; // Sudah diatur di atas, tapi untuk kejelasan
      newPompa3Status = false; // Matikan pompa air bersih (tidak perlu isi tangki penuh)
      
      // Pompa 2 (air kotor) TETAP bisa beroperasi berdasarkan turbidity untuk pembuangan
      if (turbidity < TURBIDITY_LOW) { // Air kotor perlu dibuang
        newPompa2Status = true;
        Serial.println("TANGKI PENUH: Pompa 1&3 mati, Pompa 2 hidup (buang air kotor)");
      } else {
        newPompa2Status = false;
        Serial.println("TANGKI PENUH: Semua pompa mati (air sudah bersih)");
      }
      
    } else {
      // TANGKI TIDAK PENUH (<80%) - Pompa 2 & 3 berdasarkan turbidity
      if (turbidity < TURBIDITY_LOW) { // Air kotor
        newPompa2Status = true;
        newPompa3Status = false;
        Serial.println("MODE: Air kotor terdeteksi - Pompa 2 hidup, Pompa 3 mati");
      } else if (turbidity > TURBIDITY_HIGH) { // Air bersih
        newPompa3Status = true;
        newPompa2Status = false;
        Serial.println("MODE: Air bersih terdeteksi - Pompa 3 hidup, Pompa 2 mati");
      } else {
        // Jika di tengah (unclear), tetap gunakan status sebelumnya
        Serial.println("MODE: Turbidity unclear - status pompa 2&3 tidak berubah");
      }
    }
    
    // Update status pompa
    pompa1Aktif = newPompa1Status;
    pompa2Aktif = newPompa2Status;
    pompa3Aktif = newPompa3Status;

    // Gunakan fungsi setRelay 
    setRelay(RELAY_POMPA1, pompa1Aktif, lastPompa1, "Pompa 1");
    setRelay(RELAY_POMPA2, pompa2Aktif, lastPompa2, "Pompa 2");
    setRelay(RELAY_POMPA3, pompa3Aktif, lastPompa3, "Pompa 3");

  } else if (modePompa == "manual") {
    // Hanya ikuti perintah dari server
    ambilStatusDariServer();
    
    // Update relay dengan fungsi yang sudah diperbaiki
    setRelay(RELAY_POMPA1, pompa1Aktif, lastPompa1, "Pompa 1");
    setRelay(RELAY_POMPA2, pompa2Aktif, lastPompa2, "Pompa 2");
    setRelay(RELAY_POMPA3, pompa3Aktif, lastPompa3, "Pompa 3");
  }


  // Tampilkan status pompa 
  Serial.println("=== STATUS POMPA ===");
  Serial.printf("Pompa 1 (Ultrasonik) : %s\n", pompa1Aktif ? "HIDUP" : "MATI");
  Serial.printf("Pompa 2 (Air Kotor)  : %s\n", pompa2Aktif ? "HIDUP" : "MATI");
  Serial.printf("Pompa 3 (Air Bersih) : %s\n", pompa3Aktif ? "HIDUP" : "MATI");
  Serial.println("====================================\n");

  // Kirim data sensor + status pompa hanya di mode otomatis
  if (WiFi.status() == WL_CONNECTED) {
    // Kirim tinggi air yang sudah dikonversi
    kirimDataAir(tinggiAir); // Kirim tinggi air sebenarnya, bukan jarak sensor
    kirimDataJernih(turbidity);

    if (modePompa == "otomatis") {
      kirimStatusPompa(1, pompa1Aktif);
      kirimStatusPompa(2, pompa2Aktif);
      kirimStatusPompa(3, pompa3Aktif);
    }
  } else {
    Serial.println("WiFi tidak terhubung. Data tidak dikirim.");
  }

  delay(3000);
}