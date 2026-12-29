#include <Arduino.h>
#include <string.h>

#include "results_manager.h"
#include "timing_common.h"
#include "web_server.h"

using namespace Timing;

namespace {

enum class StartState {
  Idle,
  SendingStart,
  Running,
};

constexpr uint32_t k_peer_timeout_ms = 8000;
constexpr uint32_t k_start_ack_timeout_ms = 4000;

StartState state = StartState::Idle;
uint32_t next_sequence = 0;
uint32_t current_sequence = 0;
uint32_t start_event_micros = 0;
uint32_t start_attempt_started_ms = 0;
uint32_t next_start_retry_ms = 0;
uint32_t next_alive_send_ms = 0;
uint32_t next_status_refresh_ms = 0;
uint32_t local_beam_clear_since_ms = 0;
uint32_t peer_beam_clear_since_ms = 0;
uint32_t last_peer_alive_ms = 0;
uint32_t last_finished_sequence = 0;
uint32_t last_finished_elapsed_us = 0;
bool local_beam_clear_tracking = false;
bool local_beam_event_qualified = false;
bool peer_beam_clear_tracking = false;
bool has_peer_alive = false;
bool has_seen_peer = false;
bool peer_beam_clear = false;
bool has_finished_sequence = false;
ResultsManager results_manager;
const char *current_start_status = "CLEAR BEAM";

bool peerIsAlive() {
  return has_peer_alive &&
         static_cast<int32_t>(millis() - last_peer_alive_ms) <
             static_cast<int32_t>(k_peer_timeout_ms);
}

void updateBeamClearQualification() {
  const uint32_t now = millis();
  if (!beamIsClear()) {
    if (local_beam_clear_tracking) {
      local_beam_event_qualified =
          static_cast<int32_t>(now - local_beam_clear_since_ms) >=
          static_cast<int32_t>(k_beam_clear_duration_ms);
    }
    local_beam_clear_tracking = false;
    return;
  }
  if (!local_beam_clear_tracking) {
    local_beam_clear_since_ms = now;
    local_beam_clear_tracking = true;
    local_beam_event_qualified = false;
  }
}

bool localBeamIsQualified() {
  return local_beam_event_qualified ||
         (local_beam_clear_tracking &&
          static_cast<int32_t>(millis() - local_beam_clear_since_ms) >=
              static_cast<int32_t>(k_beam_clear_duration_ms));
}

bool peerBeamIsQualified() {
  return peer_beam_clear && peer_beam_clear_tracking &&
         static_cast<int32_t>(millis() - peer_beam_clear_since_ms) >=
             static_cast<int32_t>(k_beam_clear_duration_ms);
}

bool readyToStart() {
  return localBeamIsQualified() && peerIsAlive() && peerBeamIsQualified();
}

const char *peerStatusText() {
  if (!peerIsAlive()) {
    return has_seen_peer ? "LINK LOST" : "LINK WAIT";
  }
  if (!peer_beam_clear) {
    return "FINISH CLEAR BEAM";
  }
  if (!peerBeamIsQualified()) {
    return "FINISH CHECKING BEAM";
  }
  return "READY FOR MEASURE";
}

void showStartScreen(const char *status) {
  current_start_status = status;
  const bool has_result = results_manager.hasLatestResultThisSession();
  const uint32_t latest_elapsed_us =
      has_result ? results_manager.latestResult().elapsed_us : 0;
  const uint8_t active_runs =
      results_manager.hasActiveMeasurement() ? 1 : 0;
  const bool beam_ok = beamIsClear() || active_runs > 0;
  char info_status[24];
  const uint32_t info_index = active_runs
                                  ? results_manager.activeIndex()
                                  : results_manager.nextIndex();
  snprintf(info_status, sizeof(info_status), "%c:%lu",
           active_runs ? 'R' : 'I', static_cast<unsigned long>(info_index));
  showGateStatus("START", has_result, latest_elapsed_us, active_runs,
                 peerIsAlive(), beam_ok, status, info_status);
}

const char *startStatusForCurrentState() {
  if (has_seen_peer && !peerIsAlive()) {
    return "LINK LOST";
  }

  switch (state) {
    case StartState::Idle:
      if (!beamIsClear()) {
        return "CLEAR BEAM";
      }
      if (!localBeamIsQualified()) {
        return "CHECKING BEAM";
      }
      if (!peerIsAlive()) {
        return "LINK WAIT";
      }
      return peerStatusText();
    case StartState::SendingStart:
      return "SENDING START";
    case StartState::Running:
      return "RUNNING";
  }
  return "CLEAR BEAM";
}

void refreshStartScreenStatus() {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - next_status_refresh_ms) < 0) {
    return;
  }
  next_status_refresh_ms = now + k_status_refresh_interval_ms;

  const char *status = startStatusForCurrentState();
  if (strcmp(status, current_start_status) != 0) {
    showStartScreen(status);
  }
}

void abortRun(const char *reason) {
  results_manager.cancelMeasurement(current_sequence);
  current_sequence = 0;
  start_event_micros = 0;
  start_attempt_started_ms = 0;
  clearBeamEvent();
  state = StartState::Idle;
  showStartScreen(reason);
}

void handleStartPacket(const RadioPacket &packet) {
  const PacketType packet_type = static_cast<PacketType>(packet.type);
  has_seen_peer = true;
  last_peer_alive_ms = millis();
  has_peer_alive = true;

  if (packet_type == PacketType::Alive) {
    const bool beam_clear =
        (packet.status_flags & k_status_beam_clear) != 0;
    if (!beam_clear) {
      peer_beam_clear_tracking = false;
    } else if (!peer_beam_clear_tracking || !peer_beam_clear) {
      peer_beam_clear_since_ms = millis();
      peer_beam_clear_tracking = true;
    }
    peer_beam_clear = beam_clear;
    return;
  }

  if (packet_type == PacketType::StartAck &&
      state == StartState::SendingStart &&
      packet.sequence == current_sequence) {
    state = StartState::Running;
    start_attempt_started_ms = 0;
    showStartScreen("RUNNING");
    return;
  }

  if (packet_type != PacketType::Finish) {
    return;
  }

  const bool active_measurement =
      (state == StartState::SendingStart || state == StartState::Running) &&
      packet.sequence == current_sequence &&
      results_manager.isMeasurementActive(current_sequence);
  if (active_measurement) {
    const uint32_t local_elapsed_us = micros() - start_event_micros;
    const uint32_t finish_elapsed_us = packet.elapsed_us;
    const uint32_t average_us = static_cast<uint32_t>(
        (static_cast<uint64_t>(local_elapsed_us) + finish_elapsed_us) / 2);

    const CompletionStatus completion =
        results_manager.completeMeasurement(
            current_sequence, average_us, local_elapsed_us, finish_elapsed_us);
    if (completion == CompletionStatus::NotActive) {
      Serial.println(F("ERROR: No matching active result to complete."));
      return;
    }
    if (completion == CompletionStatus::StorageError) {
      Serial.println(
          F("ERROR: Result kept in RAM but could not be saved to flash."));
    }

    sendPacket(PacketType::FinishAck, packet.sequence, average_us);
    next_alive_send_ms = millis();
    logElapsed(average_us, local_elapsed_us, finish_elapsed_us);
    last_finished_sequence = current_sequence;
    last_finished_elapsed_us = average_us;
    has_finished_sequence = true;
    current_sequence = 0;
    start_event_micros = 0;
    start_attempt_started_ms = 0;
    clearBeamEvent();
    state = StartState::Idle;
    showStartScreen(startStatusForCurrentState());
  } else if (has_finished_sequence &&
             packet.sequence == last_finished_sequence) {
    sendPacket(PacketType::FinishAck, packet.sequence,
               last_finished_elapsed_us);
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
  if (!results_manager.begin()) {
    Serial.println(F("ERROR: Could not load result history from flash."));
  }
  beginWebServer(results_manager);
  showStartScreen("CLEAR BEAM");
}

void loop() {
  updateBeamClearQualification();

  if (state == StartState::Running && has_peer_alive && !peerIsAlive()) {
    abortRun("LINK LOST");
  }

  RadioPacket packet{};
  if (receivePacket(packet)) {
    handleStartPacket(packet);
  }

  const size_t result_count_before_web = results_manager.resultCount();
  const uint32_t next_index_before_web = results_manager.nextIndex();
  handleWebServer();
  if (results_manager.resultCount() != result_count_before_web ||
      results_manager.nextIndex() != next_index_before_web) {
    showStartScreen(current_start_status);
  }

  uint32_t event_micros = 0;
  switch (state) {
    case StartState::Idle:
      if (readyToStart() && takeBeamEvent(event_micros)) {
        ++next_sequence;
        if (next_sequence == 0) {
          ++next_sequence;
        }
        current_sequence = next_sequence;
        start_event_micros = event_micros;
        start_attempt_started_ms = millis();
        next_start_retry_ms = 0;
        local_beam_event_qualified = false;
        results_manager.beginMeasurement(current_sequence);
        state = StartState::SendingStart;
        showStartScreen("SENDING START");
      } else if (!readyToStart()) {
        takeBeamEvent(event_micros);
        local_beam_event_qualified = false;
      }
      break;

    case StartState::SendingStart:
      takeBeamEvent(event_micros);
      if (static_cast<int32_t>(millis() - start_attempt_started_ms) >=
          static_cast<int32_t>(k_start_ack_timeout_ms)) {
        results_manager.cancelMeasurement(current_sequence);
        current_sequence = 0;
        start_event_micros = 0;
        start_attempt_started_ms = 0;
        clearBeamEvent();
        state = StartState::Idle;
        showStartScreen("START ACK TIMEOUT");
      } else if (static_cast<int32_t>(millis() - next_start_retry_ms) >= 0) {
        sendPacket(PacketType::Start, current_sequence);
        next_start_retry_ms = millis() + randomizedRetryIntervalMs();
      }
      break;

    case StartState::Running:
      takeBeamEvent(event_micros);
      break;
  }

  const bool active = results_manager.hasActiveMeasurement();
  const bool beam_ok = beamIsClear() || active;
  updateGateStatusIndicators(peerIsAlive(), beam_ok);
  updateWebStatus(current_start_status, peerIsAlive(), beam_ok);

  if (static_cast<int32_t>(millis() - next_alive_send_ms) >= 0) {
    const uint8_t flags = beamIsClear() ? k_status_beam_clear : 0;
    sendPacket(PacketType::Alive, 0, 0, flags);
    next_alive_send_ms = millis() + randomizedAliveIntervalMs();
  }

  refreshStartScreenStatus();
}
