#include <Arduino.h>

#include "timing_common.h"

using namespace Timing;

namespace {

enum class FinishState
{
  WaitingForClearBeam,
  TimingClearBeam,
  WaitingForPeer,
  WaitingForStart,
  Armed,
  SendingFinish,
};

constexpr uint32_t k_beam_clear_duration_ms = 2000;
constexpr uint32_t k_alive_interval_ms = 2000;
constexpr uint32_t k_peer_timeout_ms = 5000;

FinishState state = FinishState::WaitingForClearBeam;
uint32_t current_sequence = 0;
uint32_t start_received_micros = 0;
uint32_t finish_elapsed_us = 0;
uint32_t next_finish_retry_ms = 0;
uint32_t next_alive_send_ms = 0;
uint32_t last_peer_alive_ms = 0;
uint32_t beam_clear_since_ms = 0;
bool has_peer_alive = false;

bool peerIsAlive()
{
  if (!has_peer_alive)
  {
    return false;
  }
  return static_cast<int32_t>(
             millis() - last_peer_alive_ms) < k_peer_timeout_ms;
}

void handleFinishPacket(const RadioPacket &packet) {
  const PacketType packet_type = static_cast<PacketType>(packet.type);
  if (packet_type == PacketType::Alive) {
    last_peer_alive_ms = millis();
    has_peer_alive = true;
  } else if (packet_type == PacketType::Start) {
    if (state == FinishState::WaitingForStart &&
        peerIsAlive()) {
      current_sequence = packet.sequence;
      start_received_micros = micros();
      clearBeamEvent();
      state = FinishState::Armed;
      Serial.print(F("Start received, sequence "));
      Serial.println(current_sequence);
      showMessage("FINISH", "START OK");
    }
    if (state == FinishState::Armed &&
        packet.sequence == current_sequence) {
      sendPacket(PacketType::StartAck, packet.sequence);
    }
  } else if (packet_type == PacketType::FinishAck &&
             state == FinishState::SendingFinish &&
             packet.sequence == current_sequence) {
    clearBeamEvent();
    last_peer_alive_ms = millis();
    has_peer_alive = true;
    state = FinishState::WaitingForStart;
    showMessage("FINISH", "Ready", "Start?");
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  setupDisplay();
  setupBeamSensorAndInterrupt();
  setupRadio();
  showMessage("FINISH", "Waiting", "for beam");
}

void loop() {
  RadioPacket packet{};
  if (receivePacket(packet)) {
    handleFinishPacket(packet);
  }

  uint32_t event_micros = 0;
  switch (state) {
  case FinishState::WaitingForClearBeam:
    if (beamIsClear()) {
      beam_clear_since_ms = millis();
      state = FinishState::TimingClearBeam;
    }
    break;

  case FinishState::TimingClearBeam:
    if (!beamIsClear()) {
      state = FinishState::WaitingForClearBeam;
    } else if (static_cast<int32_t>(
                   millis() - beam_clear_since_ms) >=
               k_beam_clear_duration_ms) {
      clearBeamEvent();
      state = FinishState::WaitingForPeer;
      showMessage("FINISH", "Waiting", "for START");
    }
    break;

  case FinishState::WaitingForPeer:
    if (!beamIsClear()) {
      clearBeamEvent();
      state = FinishState::WaitingForClearBeam;
    } else if (peerIsAlive()) {
      state = FinishState::WaitingForStart;
      showMessage("FINISH", "Ready", "Start?");
    }
    break;

  case FinishState::WaitingForStart:
    if (!peerIsAlive()) {
      state = FinishState::WaitingForPeer;
      showMessage("FINISH", "No START");
    } else if (!beamIsClear()) {
      clearBeamEvent();
      state = FinishState::WaitingForClearBeam;
    }
    break;

  case FinishState::Armed:
    if (!peerIsAlive()) {
      clearBeamEvent();
      state = FinishState::WaitingForPeer;
      showMessage("FINISH", "No START");
    } else if (takeBeamEvent(event_micros)) {
      finish_elapsed_us = event_micros - start_received_micros;
      state = FinishState::SendingFinish;
      next_finish_retry_ms = 0;
      Serial.print(F("Finish measurement (us): "));
      Serial.println(finish_elapsed_us);
      showMessage("FINISH", "Sending", "result...");
    }
    break;

  case FinishState::SendingFinish:
    takeBeamEvent(event_micros);
    if (static_cast<int32_t>(
            millis() - next_finish_retry_ms) >= 0) {
      sendPacket(PacketType::Finish, current_sequence, finish_elapsed_us);
      next_finish_retry_ms = millis() + k_retry_interval_ms;
    }
    break;

  }

  if (static_cast<int32_t>(millis() - next_alive_send_ms) >= 0) {
    sendPacket(PacketType::Alive, 0);
    next_alive_send_ms = millis() + k_alive_interval_ms;
  }
}
