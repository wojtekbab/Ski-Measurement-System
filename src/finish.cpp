#include <Arduino.h>
#include <string.h>

#include "timing_common.h"

using namespace Timing;

namespace {

enum class FinishState {
  Idle,
  Armed,
  SendingFinish,
};

constexpr uint32_t k_peer_timeout_ms = 8000;

FinishState state = FinishState::Idle;
uint32_t current_sequence = 0;
uint32_t start_received_micros = 0;
uint32_t finish_elapsed_us = 0;
uint32_t last_finished_elapsed_us = 0;
uint32_t next_finish_retry_ms = 0;
uint32_t next_alive_send_ms = 0;
uint32_t next_status_refresh_ms = 0;
uint32_t beam_clear_since_ms = 0;
uint32_t last_peer_alive_ms = 0;
bool beam_clear_tracking = false;
bool has_peer_alive = false;
bool has_seen_peer = false;
bool has_finished_measurement = false;
const char *current_finish_status = "CLEAR BEAM";

bool peerIsAlive() {
  return has_peer_alive &&
         static_cast<int32_t>(millis() - last_peer_alive_ms) <
             static_cast<int32_t>(k_peer_timeout_ms);
}

void updateBeamClearQualification() {
  const uint32_t now = millis();
  if (!beamIsClear()) {
    beam_clear_tracking = false;
    return;
  }
  if (!beam_clear_tracking) {
    beam_clear_since_ms = now;
    beam_clear_tracking = true;
  }
}

bool beamIsQualifiedClear() {
  return beam_clear_tracking &&
         static_cast<int32_t>(millis() - beam_clear_since_ms) >=
             static_cast<int32_t>(k_beam_clear_duration_ms);
}

uint8_t localStatusFlags() {
  return beamIsClear() ? k_status_beam_clear : 0;
}

void showFinishScreen(const char *status) {
  current_finish_status = status;
  const bool active =
      state == FinishState::Armed || state == FinishState::SendingFinish;
  showGateStatus("FINISH", has_finished_measurement,
                 last_finished_elapsed_us, active ? 1 : 0,
                 peerIsAlive(), beamIsClear() || active, status);
}

const char *finishStatusForCurrentState() {
  if (has_seen_peer && !peerIsAlive()) {
    return "LINK LOST";
  }

  switch (state) {
    case FinishState::Idle:
      if (!beamIsClear()) {
        return "CLEAR BEAM";
      }
      if (!beamIsQualifiedClear()) {
        return "CHECKING BEAM";
      }
      return peerIsAlive() ? "READY FOR MEASURE"
                           : (has_seen_peer ? "LINK LOST" : "NO LINK");
    case FinishState::Armed:
      return "RUNNING";
    case FinishState::SendingFinish:
      return "SENDING RESULT";
  }
  return "CLEAR BEAM";
}

void refreshFinishScreenStatus() {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - next_status_refresh_ms) < 0) {
    return;
  }
  next_status_refresh_ms = now + k_status_refresh_interval_ms;

  const char *status = finishStatusForCurrentState();
  if (strcmp(status, current_finish_status) != 0) {
    showFinishScreen(status);
  }
}

void handleFinishPacket(const RadioPacket &packet) {
  const PacketType packet_type = static_cast<PacketType>(packet.type);
  has_seen_peer = true;
  last_peer_alive_ms = millis();
  has_peer_alive = true;

  if (packet_type == PacketType::Alive) {
    return;
  }

  if (packet_type == PacketType::Start) {
    if (packet.sequence == current_sequence) {
      if (state == FinishState::Armed ||
          state == FinishState::SendingFinish) {
        sendPacket(PacketType::StartAck, current_sequence);
      }
      return;
    }
    if (packet.sequence == 0 || !beamIsQualifiedClear()) {
      return;
    }

    current_sequence = packet.sequence;
    start_received_micros = micros();
    finish_elapsed_us = 0;
    clearBeamEvent();
    state = FinishState::Armed;
    sendPacket(PacketType::StartAck, current_sequence);
    showFinishScreen("RUNNING");
    return;
  }

  if (packet_type == PacketType::FinishAck &&
      state == FinishState::SendingFinish &&
      packet.sequence == current_sequence) {
    last_finished_elapsed_us =
        packet.elapsed_us == 0 ? finish_elapsed_us : packet.elapsed_us;
    has_finished_measurement = true;
    current_sequence = packet.sequence;
    state = FinishState::Idle;
    clearBeamEvent();
    next_alive_send_ms = millis();
    showFinishScreen(finishStatusForCurrentState());
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  setupDisplay();
  setupBeamSensorAndInterrupt();
  setupRadio();
  next_alive_send_ms = millis() + randomizedAliveIntervalMs();
  next_status_refresh_ms = millis() + k_status_refresh_interval_ms;
  showFinishScreen("CLEAR BEAM");
}

void loop() {
  updateBeamClearQualification();

  RadioPacket packet{};
  if (receivePacket(packet)) {
    handleFinishPacket(packet);
  }

  uint32_t event_micros = 0;
  if (state == FinishState::Armed && takeBeamEvent(event_micros)) {
    finish_elapsed_us = event_micros - start_received_micros;
    state = FinishState::SendingFinish;
    next_finish_retry_ms = 0;
    showFinishScreen("SENDING RESULT");
  } else if (state == FinishState::SendingFinish) {
    takeBeamEvent(event_micros);
    if (static_cast<int32_t>(millis() - next_finish_retry_ms) >= 0) {
      sendPacket(PacketType::Finish, current_sequence, finish_elapsed_us);
      next_finish_retry_ms = millis() + randomizedRetryIntervalMs();
    }
  } else {
    takeBeamEvent(event_micros);
  }

  const bool active =
      state == FinishState::Armed || state == FinishState::SendingFinish;
  updateGateStatusIndicators(peerIsAlive(), beamIsClear() || active);

  if (static_cast<int32_t>(millis() - next_alive_send_ms) >= 0) {
    sendPacket(PacketType::Alive, 0, 0, localStatusFlags());
    next_alive_send_ms = millis() + randomizedAliveIntervalMs();
  }

  refreshFinishScreenStatus();
}
