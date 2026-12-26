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
bool has_peer_status = false;
bool peer_beam_clear = false;
bool peer_ready = false;
uint32_t last_finished_elapsed_us = 0;
bool has_finished_measurement = false;

bool peerIsAlive()
{
  if (!has_peer_alive)
  {
    return false;
  }
  return static_cast<int32_t>(
             millis() - last_peer_alive_ms) < k_peer_timeout_ms;
}

uint8_t localStatusFlags()
{
  uint8_t flags = 0;
  if (beamIsClear())
  {
    flags |= k_status_beam_clear;
  }
  if (beamIsClear() &&
      (state == FinishState::WaitingForPeer ||
       state == FinishState::WaitingForStart))
  {
    flags |= k_status_ready;
  }
  return flags;
}

const char *peerStatusText()
{
  if (!peerIsAlive())
  {
    return "NO LINK";
  }
  if (!peer_beam_clear)
  {
    return "START CLEAR BEAM";
  }
  if (!peer_ready)
  {
    return "START NOT READY";
  }
  return "READY FOR MEASURE";
}

void showFinishScreen(const char *status);

void resetAfterPeerTimeout() {
  const bool active_run =
      state == FinishState::Armed || state == FinishState::SendingFinish;
  Serial.println(active_run
                     ? F("WARNING: LoRa link lost; active measurement canceled.")
                     : F("WARNING: LoRa link lost; restarting gate sequence."));
  clearBeamEvent();
  current_sequence = 0;
  start_received_micros = 0;
  finish_elapsed_us = 0;
  next_finish_retry_ms = 0;
  beam_clear_since_ms = 0;
  has_peer_alive = false;
  has_peer_status = false;
  peer_beam_clear = false;
  peer_ready = false;
  state = FinishState::WaitingForClearBeam;
  showFinishScreen("LINK LOST");
}

void showFinishScreen(const char *status) {
  const bool active_runs =
      state == FinishState::Armed || state == FinishState::SendingFinish;
  const bool beam_ok = beamIsClear() || active_runs;
  showGateStatus("FINISH", has_finished_measurement,
                 last_finished_elapsed_us, active_runs ? 1 : 0,
                 peerIsAlive(), beam_ok, status);
}

void handleFinishPacket(const RadioPacket &packet) {
  const PacketType packet_type = static_cast<PacketType>(packet.type);
  last_peer_alive_ms = millis();
  has_peer_alive = true;

  if (packet_type == PacketType::Alive) {
    const bool status_changed =
        !has_peer_status ||
        peer_beam_clear != ((packet.status_flags & k_status_beam_clear) != 0) ||
        peer_ready != ((packet.status_flags & k_status_ready) != 0);
    has_peer_status = true;
    peer_beam_clear = (packet.status_flags & k_status_beam_clear) != 0;
    peer_ready = (packet.status_flags & k_status_ready) != 0;
    if (status_changed &&
        (state == FinishState::WaitingForPeer ||
         state == FinishState::WaitingForStart))
    {
      showFinishScreen(peerStatusText());
    }
  } else if (packet_type == PacketType::Start) {
    peer_ready = false;
    if (state == FinishState::WaitingForStart &&
        peerIsAlive() &&
        beamIsClear()) {
      current_sequence = packet.sequence;
      start_received_micros = micros();
      clearBeamEvent();
      state = FinishState::Armed;
      Serial.print(F("Start received, sequence "));
      Serial.println(current_sequence);
      showFinishScreen("RUNNING");
    }
    if (state == FinishState::Armed &&
        packet.sequence == current_sequence) {
      sendPacket(PacketType::StartAck, packet.sequence);
    }
  } else if (packet_type == PacketType::FinishAck &&
             state == FinishState::SendingFinish &&
             packet.sequence == current_sequence) {
    clearBeamEvent();
    peer_ready = false;
    last_finished_elapsed_us =
        packet.elapsed_us == 0 ? finish_elapsed_us : packet.elapsed_us;
    has_finished_measurement = true;
    state = FinishState::WaitingForStart;
    showFinishScreen(peerStatusText());
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  setupDisplay();
  setupBeamSensorAndInterrupt();
  setupRadio();
  next_alive_send_ms = millis() + randomizedAliveIntervalMs();
  showFinishScreen("CLEAR BEAM");
}

void loop() {
  if (has_peer_alive && !peerIsAlive()) {
    resetAfterPeerTimeout();
  }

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
      showFinishScreen("CLEAR BEAM");
    } else if (static_cast<int32_t>(
                   millis() - beam_clear_since_ms) >=
               k_beam_clear_duration_ms) {
      clearBeamEvent();
      state = FinishState::WaitingForPeer;
      showFinishScreen(peerStatusText());
    }
    break;

  case FinishState::WaitingForPeer:
    if (!beamIsClear()) {
      clearBeamEvent();
      state = FinishState::WaitingForClearBeam;
      showFinishScreen("CLEAR BEAM");
    } else if (peerIsAlive()) {
      state = FinishState::WaitingForStart;
      showFinishScreen(peerStatusText());
    }
    break;

  case FinishState::WaitingForStart:
    if (!peerIsAlive()) {
      resetAfterPeerTimeout();
    } else if (!beamIsClear()) {
      clearBeamEvent();
      state = FinishState::WaitingForClearBeam;
      showFinishScreen("CLEAR BEAM");
    }
    break;

  case FinishState::Armed:
    if (!peerIsAlive()) {
      resetAfterPeerTimeout();
    } else if (takeBeamEvent(event_micros)) {
      finish_elapsed_us = event_micros - start_received_micros;
      state = FinishState::SendingFinish;
      next_finish_retry_ms = 0;
      Serial.print(F("Finish measurement (us): "));
      Serial.println(finish_elapsed_us);
      showFinishScreen("SENDING RESULT");
    }
    break;

  case FinishState::SendingFinish:
    takeBeamEvent(event_micros);
    if (!peerIsAlive()) {
      resetAfterPeerTimeout();
    } else if (static_cast<int32_t>(
                   millis() - next_finish_retry_ms) >= 0) {
      sendPacket(PacketType::Finish, current_sequence, finish_elapsed_us);
      next_finish_retry_ms = millis() + k_retry_interval_ms;
    }
    break;

  }

  updateGateStatusIndicators(
      peerIsAlive(),
      beamIsClear() || state == FinishState::Armed ||
          state == FinishState::SendingFinish);

  if (static_cast<int32_t>(millis() - next_alive_send_ms) >= 0) {
    sendPacket(PacketType::Alive, 0, 0, localStatusFlags());
    next_alive_send_ms = millis() + randomizedAliveIntervalMs();
  }
}
