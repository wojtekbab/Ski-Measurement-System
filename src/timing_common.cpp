#include "timing_common.h"

#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <LoRa.h>
#include <SPI.h>
#include <Wire.h>
#include <esp_system.h>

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
bool gate_indicators_initialized = false;
bool gate_link_ok = false;
bool gate_beam_ok = false;
bool gate_indicator_phase = false;
uint8_t gate_link_indicator_x = 0;
uint8_t gate_beam_indicator_x = 0;
volatile bool beam_event_pending = false;
volatile uint32_t beam_event_micros = 0;

void drawGateIndicator(uint8_t x, bool healthy, bool blink_phase) {
  display.fillCircle(x, 4, 2, SSD1306_BLACK);
  if (healthy) {
    display.fillCircle(x, 4, 2, SSD1306_WHITE);
  } else if (blink_phase) {
    display.drawCircle(x, 4, 2, SSD1306_WHITE);
  }
}

bool gateIndicatorBlinkPhase() {
  return ((millis() / 350) % 2) != 0;
}

void IRAM_ATTR onBeamFalling() {
  if (!beam_event_pending) {
    beam_event_micros = micros();
    beam_event_pending = true;
  }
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

uint32_t randomizedAliveIntervalMs() {
  constexpr uint32_t k_base_interval_ms = 2000;
  constexpr uint32_t k_jitter_ms = 250;
  return k_base_interval_ms - k_jitter_ms +
         esp_random() % (2 * k_jitter_ms + 1);
}

uint32_t randomizedRetryIntervalMs() {
  return k_retry_interval_ms + esp_random() % (k_retry_jitter_ms + 1);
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

bool sendPacket(PacketType type, uint32_t sequence, uint32_t elapsed_us,
                uint8_t status_flags) {
  const RadioPacket packet{k_packet_magic, static_cast<uint8_t>(type),
                           status_flags, sequence, elapsed_us};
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
  if (packet.type < static_cast<uint8_t>(PacketType::Alive) ||
      packet.type > static_cast<uint8_t>(PacketType::FinishAck)) {
    Serial.println(F("WARNING: Ignored packet with unknown type."));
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
                    bool link_ok, bool beam_ok, const char *status,
                    const char *info) {
  if (!display_available) {
    return;
  }

  gate_link_ok = link_ok;
  gate_beam_ok = beam_ok;
  gate_indicator_phase = gateIndicatorBlinkPhase();
  gate_indicators_initialized = true;

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(gate_name);

  constexpr uint8_t k_active_label_x = 55;
  constexpr uint8_t k_link_label_x = 88;
  constexpr uint8_t k_beam_label_x = 108;
  gate_link_indicator_x = k_link_label_x + 9;
  gate_beam_indicator_x = k_beam_label_x + 9;

  display.setCursor(k_active_label_x, 0);
  display.print(F("A:"));
  display.print(active_runs);
  display.setCursor(k_link_label_x, 0);
  display.print(F("L"));
  drawGateIndicator(gate_link_indicator_x, link_ok, gate_indicator_phase);
  display.setCursor(k_beam_label_x, 0);
  display.print(F("B"));
  drawGateIndicator(gate_beam_indicator_x, beam_ok, gate_indicator_phase);
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  display.setCursor(0, 17);
  display.print(F("LAST"));
  display.setCursor(0, 27);
  display.print(F("TIME"));
  const uint32_t centiseconds = has_result
                                    ? static_cast<uint32_t>(
                                          (static_cast<uint64_t>(
                                               latest_elapsed_us) +
                                           5000) /
                                          10000)
                                    : 0;
  if (!has_result || centiseconds < 6000) {
    display.setTextSize(3);
    display.setCursor(29, 17);
    if (has_result) {
      display.print(static_cast<double>(latest_elapsed_us) / 1000000.0, 2);
    } else {
      display.print(F("--.--"));
    }

    display.setTextSize(1);
    display.setCursor(121, 38);
    display.print(F("s"));
  } else {
    const uint32_t total_seconds = centiseconds / 100;
    const uint32_t minutes = total_seconds / 60;
    const uint8_t seconds = static_cast<uint8_t>(total_seconds % 60);
    const uint8_t fractional = static_cast<uint8_t>(centiseconds % 100);
    const int16_t text_width = minutes < 10 ? 84 : 96;

    display.setTextSize(2);
    display.setCursor(29 + (99 - text_width) / 2, 20);
    display.print(minutes);
    display.print(':');
    if (seconds < 10) {
      display.print('0');
    }
    display.print(static_cast<unsigned int>(seconds));
    display.print('.');
    if (fractional < 10) {
      display.print('0');
    }
    display.print(static_cast<unsigned int>(fractional));
  }

  display.drawFastHLine(0, 47, 128, SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 55);
  display.print(status);
  if (info != nullptr) {
    int16_t info_x = 0;
    int16_t info_y = 0;
    uint16_t info_width = 0;
    uint16_t info_height = 0;
    display.getTextBounds(info, 0, 55, &info_x, &info_y, &info_width,
                          &info_height);
    display.setCursor(128 - info_width, 55);
    display.print(info);
  }
  display.display();
}

void updateGateStatusIndicators(bool link_ok, bool beam_ok) {
  if (!display_available) {
    return;
  }

  const bool blink_phase = gateIndicatorBlinkPhase();
  const bool has_warning = !link_ok || !beam_ok;
  if (gate_indicators_initialized && link_ok == gate_link_ok &&
      beam_ok == gate_beam_ok &&
      (!has_warning || blink_phase == gate_indicator_phase)) {
    return;
  }

  gate_indicators_initialized = true;
  gate_link_ok = link_ok;
  gate_beam_ok = beam_ok;
  gate_indicator_phase = blink_phase;
  drawGateIndicator(gate_link_indicator_x, link_ok, blink_phase);
  drawGateIndicator(gate_beam_indicator_x, beam_ok, blink_phase);
  display.display();
}

}  // namespace Timing
