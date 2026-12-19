#include <Arduino.h>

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

  constexpr uint32_t k_beam_clear_duration_ms = 2000;
  constexpr uint32_t k_alive_interval_ms = 2000;
  constexpr uint32_t k_peer_timeout_ms = 5000;

  StartState state = StartState::WaitingForClearBeam;
  uint32_t next_sequence = 0;
  uint32_t current_sequence = 0;
  uint32_t start_event_micros = 0;
  uint32_t beam_clear_since_ms = 0;
  uint32_t next_start_retry_ms = 0;
  uint32_t next_alive_send_ms = 0;
  uint32_t last_peer_alive_ms = 0;
  bool has_peer_alive = false;
  uint32_t last_finished_sequence = 0;
  bool has_finished_sequence = false;
  ResultsManager results_manager;
  const char *current_start_status = "CLEAR BEAM";

  bool peerIsAlive();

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

  bool peerIsAlive()
  {
    if (!has_peer_alive)
    {
      return false;
    }
    return static_cast<int32_t>(
               millis() - last_peer_alive_ms) < k_peer_timeout_ms;
  }

  bool shouldSendAlive()
  {
    if (state == StartState::SendingStart ||
        state == StartState::WaitingForFinish)
    {
      return true;
    }
    return beamIsClear() &&
           (state == StartState::WaitingForPeer ||
            state == StartState::Ready);
  }

  void resetAfterPeerTimeout()
  {
    if (results_manager.hasActiveMeasurement())
    {
      results_manager.cancelMeasurement(current_sequence);
      Serial.println(
          F("WARNING: LoRa link lost; active measurement canceled."));
    }
    else
    {
      Serial.println(F("WARNING: LoRa link lost; restarting gate sequence."));
    }

    clearBeamEvent();
    current_sequence = 0;
    start_event_micros = 0;
    beam_clear_since_ms = 0;
    has_peer_alive = false;
    state = StartState::WaitingForClearBeam;
    showStartScreen("LINK LOST");
  }

  void handleStartPacket(const RadioPacket &packet)
  {
    const PacketType packet_type = static_cast<PacketType>(packet.type);
    if (packet_type == PacketType::Alive)
    {
      last_peer_alive_ms = millis();
      has_peer_alive = true;
      return;
    }

    const bool active_measurement =
        (state == StartState::SendingStart ||
         state == StartState::WaitingForFinish) &&
        results_manager.isMeasurementActive(current_sequence);
    if (packet_type == PacketType::StartAck &&
        state == StartState::SendingStart &&
        packet.sequence == current_sequence)
    {
      state = StartState::WaitingForFinish;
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

        sendPacket(PacketType::FinishAck, packet.sequence, average_us);
        logElapsed(average_us, local_elapsed_us, finish_elapsed_us);
        clearBeamEvent();
        state = StartState::Ready;
        last_finished_sequence = current_sequence;
        has_finished_sequence = true;

        showStartScreen(peerIsAlive() ? "READY" : "NO LINK");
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
      showStartScreen("LINK WAIT");
    }
    break;

  case StartState::WaitingForPeer:
    if (!beamIsClear())
    {
      clearBeamEvent();
      state = StartState::WaitingForClearBeam;
      showStartScreen("CLEAR BEAM");
    }
    else if (peerIsAlive())
    {
      state = StartState::Ready;
      showStartScreen("READY");
    }
    break;

  case StartState::Ready:
    if (!peerIsAlive())
    {
      resetAfterPeerTimeout();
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
      Serial.print(F("Start beam broken, sequence "));
      Serial.println(current_sequence);
      showStartScreen("SENDING START");
    }
    break;

  case StartState::SendingStart:
  // just to reset interrupt flag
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
    next_start_retry_ms = millis() + k_retry_interval_ms;
  }

  if (static_cast<int32_t>(millis() - next_alive_send_ms) >= 0)
  {
    if (shouldSendAlive())
    {
      sendPacket(PacketType::Alive, 0);
    }
    next_alive_send_ms = millis() + k_alive_interval_ms;
  }
}
