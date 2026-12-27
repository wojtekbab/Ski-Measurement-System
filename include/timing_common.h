#pragma once

#include <Arduino.h>

namespace Timing {

constexpr uint32_t k_retry_interval_ms = 300;
constexpr uint32_t k_retry_jitter_ms = 100;
constexpr uint32_t k_beam_clear_duration_ms = 1000;
constexpr uint32_t k_status_refresh_interval_ms = 250;
constexpr uint8_t k_packet_magic = 0xA7;
constexpr uint8_t k_status_beam_clear = 1 << 0;
constexpr uint8_t k_status_ready = 1 << 1;
constexpr uint8_t k_status_peer_link = 1 << 2;
constexpr uint8_t k_status_run_active = 1 << 3;
constexpr uint32_t k_run_sync_grace_ms = 2500;
constexpr uint8_t k_run_sync_mismatch_limit = 2;

enum class PacketType : uint8_t {
  Alive = 1,
  Start = 2,
  StartAck = 3,
  Finish = 4,
  FinishAck = 5,
};

struct __attribute__((packed)) RadioPacket {
  uint8_t magic;
  uint8_t type;
  uint8_t status_flags;
  uint32_t sequence;
  uint32_t elapsed_us;
};

static_assert(sizeof(RadioPacket) == 11, "Unexpected radio packet layout.");

void setupDisplay();
void setupBeamSensorAndInterrupt();
bool beamIsClear();
void clearBeamEvent();
void setupRadio();
bool takeBeamEvent(uint32_t &event_micros);
bool sendPacket(PacketType type, uint32_t sequence, uint32_t elapsed_us = 0,
                uint8_t status_flags = 0);
bool receivePacket(RadioPacket &packet);
uint32_t randomizedAliveIntervalMs();
uint32_t randomizedRetryIntervalMs();
void showMessage(const char *line1, const char *line2 = nullptr,
                 const char *line3 = nullptr);
void logElapsed(uint32_t average_us, uint32_t start_us, uint32_t finish_us);
void showGateStatus(const char *gate_name, bool has_result,
                    uint32_t latest_elapsed_us, uint8_t active_runs,
                    bool link_ok, bool beam_ok, const char *status,
                    const char *info = nullptr);
void updateGateStatusIndicators(bool link_ok, bool beam_ok);

}  // namespace Timing
