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

  void showStartScreen(const char *status)
  {
    const bool has_result = results_manager.hasLatestResultThisSession();
    const uint32_t latest_elapsed_us =
        has_result ? results_manager.latestResult().elapsed_us : 0;
    const uint8_t active_runs =
        results_manager.hasActiveMeasurement() ? 1 : 0;
    showGateStatus("START GATE", has_result, latest_elapsed_us, active_runs,
                   status);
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
      showStartScreen("WAITING FOR FINISH");
    }
    else if (packet_type == PacketType::Finish &&
             ((active_measurement &&
               packet.sequence == current_sequence) ||
              (has_finished_sequence &&
               packet.sequence == last_finished_sequence)))
    {
      const uint32_t finish_received_micros = micros();
      sendPacket(PacketType::FinishAck, packet.sequence);
      if ((state != StartState::SendingStart &&
           state != StartState::WaitingForFinish) ||
          packet.sequence != current_sequence)
      {
        return;
      }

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

      logElapsed(average_us, local_elapsed_us, finish_elapsed_us);
      clearBeamEvent();
      state = StartState::Ready;
      last_finished_sequence = current_sequence;
      has_finished_sequence = true;

      showStartScreen(peerIsAlive() ? "READY - BREAK BEAM"
                                    : "NO FINISH CONNECTION");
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
  showStartScreen("CLEAR BEAM TO START");
}

void loop()
{
  RadioPacket packet{};
  if (receivePacket(packet))
  {
    handleStartPacket(packet);
  }
  handleWebServer();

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
      showStartScreen("CLEAR BEAM TO START");
    }
    else if (static_cast<int32_t>(
                 millis() - beam_clear_since_ms) >=
             k_beam_clear_duration_ms)
    {
      clearBeamEvent();
      state = StartState::WaitingForPeer;
      showStartScreen("WAITING FOR FINISH");
    }
    break;

  case StartState::WaitingForPeer:
    if (!beamIsClear())
    {
      clearBeamEvent();
      state = StartState::WaitingForClearBeam;
      showStartScreen("CLEAR BEAM TO START");
    }
    else if (peerIsAlive())
    {
      state = StartState::Ready;
      showStartScreen("READY - BREAK BEAM");
    }
    break;

  case StartState::Ready:
    if (!peerIsAlive())
    {
      state = StartState::WaitingForPeer;
      showStartScreen("NO FINISH CONNECTION");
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
      showStartScreen("SENDING TO FINISH");
    }
    break;

  case StartState::SendingStart:
  // just to reset interrupt flag
  case StartState::WaitingForFinish:
    takeBeamEvent(event_micros);
    break;
  }

  if (state == StartState::SendingStart &&
      static_cast<int32_t>(millis() - next_start_retry_ms) >= 0)
  {
    sendPacket(PacketType::Start, current_sequence);
    next_start_retry_ms = millis() + k_retry_interval_ms;
  }

  if (static_cast<int32_t>(millis() - next_alive_send_ms) >= 0)
  {
    sendPacket(PacketType::Alive, 0);
    next_alive_send_ms = millis() + k_alive_interval_ms;
  }
}
