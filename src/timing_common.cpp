#include "timing_common.h"

#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <LoRa.h>
#include <SPI.h>
#include <Wire.h>

namespace Timing {
namespace {

constexpr int k_beam_sensor_pin = 4;
constexpr int k_lora_sck_pin = 5;
constexpr int k_lora_miso_pin = 19;
constexpr int k_lora_mosi_pin = 27;
constexpr int k_lora_cs_pin = 18;
constexpr int k_lora_reset_pin = 14;
constexpr int k_lora_irq_pin = 26;
constexpr long k_lora_frequency_hz = 868000000L;
constexpr uint8_t k_oled_address = 0x3C;

Adafruit_SSD1306 display(128, 64, &Wire, -1);
bool display_available = false;
volatile bool beam_event_pending = false;
volatile uint32_t beam_event_micros = 0;

void IRAM_ATTR onBeamFalling() {
  beam_event_micros = micros();
  beam_event_pending = true;
}

}  // namespace

void setupDisplay() {
  Wire.begin(21, 22);
  display_available =
      display.begin(SSD1306_SWITCHCAPVCC, k_oled_address, false, false);
  if (!display_available) {
    Serial.println(
        F("ERROR: OLED initialization failed; continuing without display."));
  }
}

void setupBeamSensorAndInterrupt() {
  pinMode(k_beam_sensor_pin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(k_beam_sensor_pin), onBeamFalling,
                  FALLING);
}

bool beamIsClear() {
  return digitalRead(k_beam_sensor_pin) == HIGH;
}

void clearBeamEvent() {
  noInterrupts();
  beam_event_pending = false;
  interrupts();
}

void setupRadio() {
  SPI.begin(k_lora_sck_pin, k_lora_miso_pin, k_lora_mosi_pin, k_lora_cs_pin);
  LoRa.setPins(k_lora_cs_pin, k_lora_reset_pin, k_lora_irq_pin);
  if (!LoRa.begin(k_lora_frequency_hz)) {
    Serial.println(F("ERROR: LoRa initialization failed."));
    showMessage("LoRa error");
    while (true) {
      delay(1000);
    }
  }
  LoRa.enableCrc();
}

bool takeBeamEvent(uint32_t &event_micros) {
  noInterrupts();
  const bool pending = beam_event_pending;
  if (pending) {
    event_micros = beam_event_micros;
    beam_event_pending = false;
  }
  interrupts();
  return pending;
}

bool sendPacket(PacketType type, uint32_t sequence, uint32_t elapsed_us) {
  const RadioPacket packet{k_packet_magic, static_cast<uint8_t>(type), sequence,
                           elapsed_us};
  if (!LoRa.beginPacket()) {
    Serial.println(F("ERROR: LoRa packet could not be started."));
    return false;
  }

  LoRa.write(reinterpret_cast<const uint8_t *>(&packet), sizeof(packet));
  if (LoRa.endPacket() != 1) {
    Serial.println(F("ERROR: LoRa packet transmission failed."));
    return false;
  }
  return true;
}

bool receivePacket(RadioPacket &packet) {
  const int packetSize = LoRa.parsePacket();
  if (packetSize == 0) {
    return false;
  }

  if (packetSize != static_cast<int>(sizeof(packet))) {
    while (LoRa.available()) {
      LoRa.read();
    }
    Serial.println(F("WARNING: Ignored packet with unexpected size."));
    return false;
  }

  uint8_t *bytes = reinterpret_cast<uint8_t *>(&packet);
  for (size_t i = 0; i < sizeof(packet); ++i) {
    if (!LoRa.available()) {
      Serial.println(F("WARNING: Incomplete LoRa packet."));
      return false;
    }
    bytes[i] = static_cast<uint8_t>(LoRa.read());
  }

  if (packet.magic != k_packet_magic) {
    Serial.println(F("WARNING: Ignored packet with invalid marker."));
    return false;
  }
  return true;
}

void showMessage(const char *line1, const char *line2, const char *line3) {
  Serial.println(line1);
  if (line2 != nullptr) {
    Serial.println(line2);
  }
  if (line3 != nullptr) {
    Serial.println(line3);
  }

  if (!display_available) {
    return;
  }

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(0, 0);
  display.println(line1);
  if (line2 != nullptr) {
    display.println(line2);
  }
  if (line3 != nullptr) {
    display.println(line3);
  }
  display.display();
}

void logElapsed(uint32_t average_us, uint32_t start_us, uint32_t finish_us) {
  Serial.print(F("Result: "));
  Serial.print(static_cast<double>(average_us) / 1000000.0, 2);
  Serial.println(F(" s"));
  Serial.print(F("Start: "));
  Serial.print(static_cast<double>(start_us) / 1000000.0, 3);
  Serial.println(F(" s"));
  Serial.print(F("Finish: "));
  Serial.print(static_cast<double>(finish_us) / 1000000.0, 3);
  Serial.println(F(" s"));
}

void showGateStatus(const char *gate_name, bool has_result,
                    uint32_t latest_elapsed_us, uint8_t active_runs,
                    const char *status) {
  if (!display_available) {
    return;
  }

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(gate_name);
  display.setCursor(70, 0);
  display.print(F("ACTIVE: "));
  display.print(active_runs);
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  display.setCursor(0, 14);
  display.print(F("LAST TIME"));
  display.setTextSize(2);
  display.setCursor(0, 25);
  if (has_result) {
    display.print(static_cast<double>(latest_elapsed_us) / 1000000.0, 2);
    display.print(F(" s"));
  } else {
    display.print(F("--.-- s"));
  }

  display.drawFastHLine(0, 47, 128, SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 55);
  display.print(status);
  display.display();
}

}  // namespace Timing
