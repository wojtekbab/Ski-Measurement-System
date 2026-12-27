#include <Arduino.h>
#include <string.h>

#include "results_manager.h"
#include "timing_common.h"
#include "web_server.h"

using namespace Timing;

namespace
{

  enum class StartState
  {
    WaitingForClearBeam,
    TimingClearBeam,
    WaitingForPeer,
    Ready,
    SendingStart,
    WaitingForFinish,
  };

  constexpr uint32_t k_peer_timeout_ms = 8000;
  constexpr uint32_t k_start_ack_timeout_ms = 4000;

  StartState state = StartState::WaitingForClearBeam;
  uint32_t next_sequence = 0;
  uint32_t current_sequence = 0;
  uint32_t start_event_micros = 0;
  uint32_t beam_clear_since_ms = 0;
  uint32_t next_start_retry_ms = 0;
  uint32_t start_attempt_started_ms = 0;
  uint32_t next_alive_send_ms = 0;
  uint32_t next_status_refresh_ms = 0;
  uint32_t run_confirmed_ms = 0;
  uint32_t last_peer_alive_ms = 0;
  bool has_peer_alive = false;
  bool has_seen_peer = false;
  bool has_peer_status = false;
  bool peer_beam_clear = false;
  bool peer_ready = false;
  bool peer_link_ok = false;
  bool peer_run_active = false;
  uint32_t peer_run_sequence = 0;
  uint8_t peer_run_mismatch_count = 0;
  uint32_t last_finished_sequence = 0;
  bool has_finished_sequence = false;
  ResultsManager results_manager;
  const char *current_start_status = "CLEAR BEAM";

  bool peerIsAlive();

  bool peerIsReady()
  {
    return peerIsAlive() && peer_link_ok && peer_ready;
  }

  bool localRunIsActive()
  {
    return results_manager.hasActiveMeasurement() &&
           (state == StartState::SendingStart ||
            state == StartState::WaitingForFinish);
  }

  uint32_t localRunSequence()
  {
    return localRunIsActive() ? current_sequence : 0;
  }

  uint8_t localStatusFlags()
  {
    uint8_t flags = 0;
    if (beamIsClear())
    {
      flags |= k_status_beam_clear;
    }
    if (beamIsClear() &&
        (state == StartState::WaitingForPeer || state == StartState::Ready))
    {
      flags |= k_status_ready;
    }
    if (peerIsAlive())
    {
      flags |= k_status_peer_link;
    }
    if (localRunIsActive())
    {
      flags |= k_status_run_active;
    }
    return flags;
  }

  const char *peerStatusText()
  {
    if (!peerIsAlive())
    {
      return has_seen_peer ? "LINK LOST" : "LINK WAIT";
    }
    if (!peer_link_ok)
    {
      return "FINISH NO LINK";
    }
    if (!peer_beam_clear)
    {
      return "FINISH CLEAR BEAM";
    }
    if (!peer_ready)
    {
      return "FINISH NOT READY";
    }
    return "READY FOR MEASURE";
  }

  void showStartScreen(const char *status)
  {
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

  const char *startStatusForCurrentState()
  {
    if (has_seen_peer && !peerIsAlive())
    {
      return "LINK LOST";
    }

    switch (state)
    {
    case StartState::WaitingForClearBeam:
      return beamIsClear() ? "CHECKING BEAM" : "CLEAR BEAM";
    case StartState::TimingClearBeam:
      return "CHECKING BEAM";
    case StartState::WaitingForPeer:
    case StartState::Ready:
      return peerStatusText();
    case StartState::SendingStart:
      return "SENDING START";
    case StartState::WaitingForFinish:
      return "RUNNING";
    }
    return "CLEAR BEAM";
  }

  void refreshStartScreenStatus()
  {
    const uint32_t now = millis();
    if (static_cast<int32_t>(now - next_status_refresh_ms) < 0)
    {
      return;
    }
    next_status_refresh_ms = now + k_status_refresh_interval_ms;

    const char *status = startStatusForCurrentState();
    if (strcmp(status, current_start_status) != 0)
    {
      showStartScreen(status);
    }
  }

  bool peerIsAlive()
  {
    if (!has_peer_alive)
    {
      return false;
    }
    return static_cast<int32_t>(
               millis() - last_peer_alive_ms) < k_peer_timeout_ms;
  }

  void resetAfterPeerTimeout()
  {
    const bool active_measurement = results_manager.hasActiveMeasurement();
    if (active_measurement)
    {
      results_manager.cancelMeasurement(current_sequence);
      Serial.println(
          F("WARNING: LoRa link lost; active measurement canceled."));
    }
    else
    {
      Serial.println(F("WARNING: LoRa link lost; waiting for connection."));
    }

    clearBeamEvent();
    if (active_measurement)
    {
      current_sequence = 0;
      start_event_micros = 0;
      start_attempt_started_ms = 0;
      beam_clear_since_ms = 0;
      state = StartState::WaitingForClearBeam;
    }
    else if (state == StartState::Ready)
    {
      state = StartState::WaitingForPeer;
    }
    has_peer_alive = false;
    has_peer_status = false;
    peer_beam_clear = false;
    peer_ready = false;
    peer_link_ok = false;
    peer_run_active = false;
    peer_run_sequence = 0;
    peer_run_mismatch_count = 0;
    showStartScreen("LINK LOST");
  }

  void resetAfterPeerRunMismatch()
  {
    results_manager.cancelMeasurement(current_sequence);
    Serial.println(F("WARNING: FINISH run state mismatch; measurement canceled."));
    clearBeamEvent();
    current_sequence = 0;
    start_event_micros = 0;
    start_attempt_started_ms = 0;
    beam_clear_since_ms = 0;
    run_confirmed_ms = 0;
    peer_run_mismatch_count = 0;
    state = StartState::WaitingForClearBeam;
    showStartScreen("RUN SYNC LOST");
  }

  void handleStartPacket(const RadioPacket &packet)
  {
    const PacketType packet_type = static_cast<PacketType>(packet.type);
    has_seen_peer = true;
    const bool link_was_alive = peerIsAlive();
    last_peer_alive_ms = millis();
    has_peer_alive = true;

    if (packet_type == PacketType::Alive)
    {
      const bool status_changed =
          !has_peer_status ||
          peer_beam_clear !=
              ((packet.status_flags & k_status_beam_clear) != 0) ||
          peer_ready != ((packet.status_flags & k_status_ready) != 0) ||
          peer_link_ok != ((packet.status_flags & k_status_peer_link) != 0) ||
          peer_run_active !=
              ((packet.status_flags & k_status_run_active) != 0) ||
          peer_run_sequence != packet.sequence;
      has_peer_status = true;
      peer_beam_clear = (packet.status_flags & k_status_beam_clear) != 0;
      peer_ready = (packet.status_flags & k_status_ready) != 0;
      peer_link_ok = (packet.status_flags & k_status_peer_link) != 0;
      peer_run_active =
          (packet.status_flags & k_status_run_active) != 0;
      peer_run_sequence = packet.sequence;
      if (state == StartState::WaitingForFinish &&
          localRunIsActive() &&
          static_cast<int32_t>(millis() - run_confirmed_ms) >=
              static_cast<int32_t>(k_run_sync_grace_ms))
      {
        if (!peer_run_active || peer_run_sequence != current_sequence)
        {
          if (++peer_run_mismatch_count >= k_run_sync_mismatch_limit)
          {
            resetAfterPeerRunMismatch();
            return;
          }
        }
        else
        {
          peer_run_mismatch_count = 0;
        }
      }
      if (!link_was_alive &&
          (state == StartState::WaitingForClearBeam ||
           state == StartState::TimingClearBeam))
      {
        showStartScreen(state == StartState::TimingClearBeam
                            ? "CHECKING BEAM"
                            : "CLEAR BEAM");
      }
      else if (status_changed &&
          (state == StartState::WaitingForPeer || state == StartState::Ready))
      {
        showStartScreen(peerStatusText());
      }
      return;
    }
    peer_ready = false;

    const bool active_measurement =
        (state == StartState::SendingStart ||
         state == StartState::WaitingForFinish) &&
        results_manager.isMeasurementActive(current_sequence);
    if (packet_type == PacketType::StartAck &&
        state == StartState::SendingStart &&
        packet.sequence == current_sequence)
    {
      state = StartState::WaitingForFinish;
      start_attempt_started_ms = 0;
      run_confirmed_ms = millis();
      peer_run_mismatch_count = 0;
      showStartScreen("RUNNING");
    }
    else if (packet_type == PacketType::Finish)
    {
      if (active_measurement && packet.sequence == current_sequence)
      {
        const uint32_t finish_received_micros = micros();
        const uint32_t local_elapsed_us =
            finish_received_micros - start_event_micros;
        const uint32_t finish_elapsed_us = packet.elapsed_us;
        const uint32_t average_us = static_cast<uint32_t>(
            (static_cast<uint64_t>(local_elapsed_us) + finish_elapsed_us) / 2);

        const CompletionStatus completion =
            results_manager.completeMeasurement(
                current_sequence, average_us, local_elapsed_us,
                finish_elapsed_us);
        if (completion == CompletionStatus::NotActive)
        {
          Serial.println(F("ERROR: No matching active result to complete."));
          return;
        }
        if (completion == CompletionStatus::StorageError)
        {
          Serial.println(
              F("ERROR: Result kept in RAM but could not be saved to flash."));
        }

        start_attempt_started_ms = 0;
        sendPacket(PacketType::FinishAck, packet.sequence, average_us);
        next_alive_send_ms = millis();
        logElapsed(average_us, local_elapsed_us, finish_elapsed_us);
        clearBeamEvent();
        state = peerIsReady() ? StartState::Ready : StartState::WaitingForPeer;
        last_finished_sequence = current_sequence;
        has_finished_sequence = true;

        showStartScreen(state == StartState::Ready ? "READY" : peerStatusText());
      }
      else if (has_finished_sequence &&
               packet.sequence == last_finished_sequence &&
               results_manager.hasLatestResult())
      {
        sendPacket(PacketType::FinishAck, packet.sequence,
                   results_manager.latestResult().elapsed_us);
      }
    }
  }

} // namespace

void setup()
{
  Serial.begin(115200);
  setupDisplay();
  setupBeamSensorAndInterrupt();
  setupRadio();
  next_alive_send_ms = millis() + randomizedAliveIntervalMs();
  next_status_refresh_ms = millis() + k_status_refresh_interval_ms;
  if (!results_manager.begin())
  {
    Serial.println(F("ERROR: Could not load result history from flash."));
  }
  beginWebServer(results_manager);
  showStartScreen("CLEAR BEAM");
}

void loop()
{
  if (has_peer_alive && !peerIsAlive())
  {
    resetAfterPeerTimeout();
  }

  RadioPacket packet{};
  if (receivePacket(packet))
  {
    handleStartPacket(packet);
  }
  const size_t result_count_before_web = results_manager.resultCount();
  const uint32_t next_index_before_web = results_manager.nextIndex();
  handleWebServer();
  if (results_manager.resultCount() != result_count_before_web ||
      results_manager.nextIndex() != next_index_before_web)
  {
    showStartScreen(current_start_status);
  }

  uint32_t event_micros = 0;
  switch (state)
  {
  case StartState::WaitingForClearBeam:
    if (beamIsClear())
    {
      beam_clear_since_ms = millis();
      state = StartState::TimingClearBeam;
    }
    break;

  case StartState::TimingClearBeam:
    if (!beamIsClear())
    {
      state = StartState::WaitingForClearBeam;
      showStartScreen("CLEAR BEAM");
    }
    else if (static_cast<int32_t>(
                 millis() - beam_clear_since_ms) >=
             k_beam_clear_duration_ms)
    {
      clearBeamEvent();
      state = StartState::WaitingForPeer;
      showStartScreen(peerStatusText());
    }
    break;

  case StartState::WaitingForPeer:
    if (!beamIsClear())
    {
      clearBeamEvent();
      state = StartState::WaitingForClearBeam;
      showStartScreen("CLEAR BEAM");
    }
    else if (peerIsReady())
    {
      state = StartState::Ready;
      showStartScreen("READY FOR MEASURE");
    }
    break;

  case StartState::Ready:
    if (!peerIsAlive())
    {
      resetAfterPeerTimeout();
    }
    else if (!peerIsReady())
    {
      state = StartState::WaitingForPeer;
      showStartScreen(peerStatusText());
    }
    else if (takeBeamEvent(event_micros))
    {
      ++next_sequence;
      if (next_sequence == 0)
      {
        ++next_sequence;
      }
      current_sequence = next_sequence;
      start_event_micros = event_micros;
      results_manager.beginMeasurement(current_sequence);
      state = StartState::SendingStart;
      next_start_retry_ms = 0;
      start_attempt_started_ms = millis();
      Serial.print(F("Start beam broken, sequence "));
      Serial.println(current_sequence);
      showStartScreen("SENDING START");
    }
    break;

  case StartState::SendingStart:
    takeBeamEvent(event_micros);
    if (static_cast<int32_t>(millis() - start_attempt_started_ms) >=
        static_cast<int32_t>(k_start_ack_timeout_ms))
    {
      results_manager.cancelMeasurement(current_sequence);
      Serial.println(
          F("WARNING: No StartAck received; start attempt canceled."));
      clearBeamEvent();
      current_sequence = 0;
      start_event_micros = 0;
      start_attempt_started_ms = 0;
      beam_clear_since_ms = 0;
      peer_run_mismatch_count = 0;
      state = StartState::WaitingForClearBeam;
      showStartScreen("START ACK TIMEOUT");
    }
    break;

  case StartState::WaitingForFinish:
    takeBeamEvent(event_micros);
    break;
  }

  updateGateStatusIndicators(peerIsAlive(),
                             beamIsClear() ||
                                 results_manager.hasActiveMeasurement());
  updateWebStatus(current_start_status, peerIsAlive(),
                  beamIsClear() || results_manager.hasActiveMeasurement());

  if (state == StartState::SendingStart &&
      static_cast<int32_t>(millis() - next_start_retry_ms) >= 0)
  {
    sendPacket(PacketType::Start, current_sequence);
    next_start_retry_ms = millis() + randomizedRetryIntervalMs();
  }

  if (static_cast<int32_t>(millis() - next_alive_send_ms) >= 0)
  {
    sendPacket(PacketType::Alive, localRunSequence(), 0, localStatusFlags());
    next_alive_send_ms = millis() + randomizedAliveIntervalMs();
  }

  refreshStartScreenStatus();
}
