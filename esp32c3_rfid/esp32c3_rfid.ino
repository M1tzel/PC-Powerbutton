#include <SPI.h>
#include <MFRC522.h>
#include <FastLED.h>
#include <WiFi.h>
#include <PubSubClient.h>

const char* ssid        = "";
const char* password    = "";
const char* mqttServer  = "";
const char* mqttUser    = "";
const char* mqttPass    = "";
const int   mqttPort    = 1883;

#define PIN_MOSI    21
#define PIN_MISO    20
#define PIN_SCK     10
#define PIN_SDA     9
#define PIN_RST     8

#define PIN_ARGB    5
#define PIN_LED     7

#define PIN_BTN0    0
#define PIN_BTN6    6

#define PIN_SW1     1
#define PIN_SW2     4
#define PIN_SW3     3

#define NUM_LEDS    1
#define BRIGHTNESS  80

CRGB leds[NUM_LEDS];

enum ARGBMode { LED_OFF, LED_SOLID, LED_BLINK, LED_PROGRAMMING };

ARGBMode currentLedMode = LED_OFF;
CRGB activeColor = CRGB::Black;

unsigned long lastLedUpdate = 0;
unsigned long solidDuration = 0;

int blinkSpeed = 0;
int blinkCount = 0;
int blinkTotal = 0;

bool ledIsOn = false;

void setARGB(CRGB color) {
  fill_solid(leds, NUM_LEDS, color);
  FastLED.show();
}

void startSolidARGB(CRGB color, unsigned long ms) {
  currentLedMode = LED_SOLID;
  activeColor = color;
  solidDuration = ms;
  lastLedUpdate = millis();
  setARGB(color);
}

void startBlinkARGB(CRGB color, int times, int ms) {
  currentLedMode = LED_BLINK;
  activeColor = color;
  blinkSpeed = ms;
  blinkTotal = times * 2;
  blinkCount = 0;
  ledIsOn = true;
  lastLedUpdate = millis();
  setARGB(color);
}

void startProgrammingARGB() {
  currentLedMode = LED_PROGRAMMING;
  ledIsOn = false;
  lastLedUpdate = millis();
}

void handleARGB() {
  unsigned long now = millis();

  if (currentLedMode == LED_SOLID) {
    if (now - lastLedUpdate >= solidDuration) {
      setARGB(CRGB::Black);
      currentLedMode = LED_OFF;
    }
  } 
  else if (currentLedMode == LED_BLINK) {
    if (now - lastLedUpdate >= blinkSpeed) {
      lastLedUpdate = now;
      blinkCount++;

      if (blinkCount >= blinkTotal) {
        setARGB(CRGB::Black);
        currentLedMode = LED_OFF;
      } else {
        ledIsOn = !ledIsOn;
        setARGB(ledIsOn ? activeColor : CRGB::Black);
      }
    }
  }
  else if (currentLedMode == LED_PROGRAMMING) {
    if (now - lastLedUpdate >= 300) {
      lastLedUpdate = now;
      ledIsOn = !ledIsOn;
      setARGB(ledIsOn ? CRGB::Yellow : CRGB::Black);
    }
  }
}

MFRC522 rfid(PIN_SDA, PIN_RST);

byte savedUID[4];
bool uidSaved = false;

WiFiClient espClient;
PubSubClient mqtt(espClient);

unsigned long lastWiFiRetry = 0;
unsigned long lastMQTTRetry = 0;

enum State { IDLE, PROGRAMMING };

State currentState = IDLE;

bool lastBtn0State = HIGH;
bool lastBtn6State = HIGH;

bool allSwitchesOn() {
  return digitalRead(PIN_SW1) == HIGH &&
         digitalRead(PIN_SW2) == HIGH &&
         digitalRead(PIN_SW3) == HIGH;
}

bool uidMatch(byte *uid) {
  for (byte i = 0; i < 4; i++) {
    if (uid[i] != savedUID[i]) return false;
  }
  return true;
}

void publishMQTT(const char* topic, const char* payload) {
  if (mqtt.connected()) {
    if (mqtt.publish(topic, payload)) {
      Serial.printf("SUCCESS: MQTT → %s : %s\n", topic, payload);
    } else {
      Serial.println("FAILED: MQTT connected, but buffer full.");
    }
  } else {
    Serial.println("MQTT not connected — message not sent.");
  }
}

void handleNetwork() {
  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWiFiRetry >= 5000) {
      lastWiFiRetry = now;

      Serial.println("Reconnecting Wi-Fi...");

      WiFi.disconnect();
      WiFi.begin(ssid, password);
    }

    return;
  }

  if (!mqtt.connected()) {
    if (now - lastMQTTRetry >= 5000) {
      lastMQTTRetry = now;

      Serial.print("Connecting to MQTT...");

      if (mqtt.connect("esp32c3-rfid", mqttUser, mqttPass)) {
        Serial.println(" connected.");
      } else {
        Serial.printf(" failed (rc=%d). Retrying in 5s.\n", mqtt.state());
      }
    }
  } else {
    mqtt.loop();
  }
}

void setup() {
  Serial.begin(115200);

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_SDA);

  rfid.PCD_Init();

  delay(50);

  FastLED.addLeds<WS2812B, PIN_ARGB, GRB>(leds, NUM_LEDS);

  FastLED.setBrightness(BRIGHTNESS);

  startSolidARGB(CRGB::White, 5000);

  pinMode(PIN_LED, OUTPUT);

  pinMode(PIN_BTN0, INPUT_PULLUP);
  pinMode(PIN_BTN6, INPUT_PULLUP);

  pinMode(PIN_SW1, INPUT_PULLDOWN);
  pinMode(PIN_SW2, INPUT_PULLDOWN);
  pinMode(PIN_SW3, INPUT_PULLDOWN);

  Serial.println("Starting network sequence...");

  WiFi.begin(ssid, password);

  WiFi.setSleep(false);

  mqtt.setServer(mqttServer, mqttPort);

  mqtt.setKeepAlive(60);

  Serial.println("Ready.");
}

void loop() {
  handleNetwork();

  handleARGB();

  digitalWrite(PIN_LED, allSwitchesOn() ? HIGH : LOW);

  bool btn0State = digitalRead(PIN_BTN0);
  bool btn6State = digitalRead(PIN_BTN6);

  if (btn0State == LOW && lastBtn0State == HIGH) {
    if (currentState == IDLE) {
      Serial.println("Programming mode — scan card to save UID.");

      publishMQTT("rfid/status", "programming");

      currentState = PROGRAMMING;

      startProgrammingARGB();
    }
  }

  lastBtn0State = btn0State;

  if (btn6State == LOW && lastBtn6State == HIGH) {
    if (allSwitchesOn()) {
      Serial.println("All switches ON.");

      publishMQTT("rfid/access", "granted");

      startSolidARGB(CRGB::Green, 2000);
    } else {
      Serial.println("Switch(es) off.");

      publishMQTT("rfid/access", "denied");

      startBlinkARGB(CRGB::Red, 5, 200);
    }
  }

  lastBtn6State = btn6State;

  if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {

    if (currentState == PROGRAMMING) {
      memcpy(savedUID, rfid.uid.uidByte, 4);

      uidSaved = true;

      Serial.print("New UID saved: ");

      for (byte i = 0; i < rfid.uid.size; i++) {
        Serial.printf("%02X ", savedUID[i]);
      }

      Serial.println();

      publishMQTT("rfid/status", "saved");

      startBlinkARGB(CRGB::Blue, 3, 150);

      currentState = IDLE;
    }
    else {
      byte *uid = rfid.uid.uidByte;

      Serial.print("Card scanned: ");

      for (byte i = 0; i < rfid.uid.size; i++) {
        Serial.printf("%02X ", uid[i]);
      }

      Serial.println();

      if (!uidSaved) {
        Serial.println("No UID saved — press Button 0 to program a card.");

        startBlinkARGB(CRGB::Blue, 2, 150);
      }
      else if (uidMatch(uid)) {
        Serial.println("Access granted.");

        publishMQTT("rfid/access", "granted");

        startSolidARGB(CRGB::Green, 1500);
      }
      else {
        Serial.println("Access denied.");

        publishMQTT("rfid/access", "denied");

        startBlinkARGB(CRGB::Red, 5, 150);
      }
    }

    rfid.PICC_HaltA();
    rfid.PCD_StopCrypto1();
  }
}