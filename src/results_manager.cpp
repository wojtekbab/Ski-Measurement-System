#include "results_manager.h"

namespace Timing {

void ResultsManager::beginMeasurement(uint32_t sequence) {
  active_sequence_ = sequence;
  has_active_measurement_ = true;
}

bool ResultsManager::completeMeasurement(uint32_t sequence,
                                         uint32_t elapsed_us,
                                         uint32_t start_elapsed_us,
                                         uint32_t finish_elapsed_us) {
  if (!isMeasurementActive(sequence)) {
    return false;
  }

  latest_result_ = {sequence, elapsed_us, start_elapsed_us,
                    finish_elapsed_us};
  has_latest_result_ = true;
  has_active_measurement_ = false;
  return true;
}

bool ResultsManager::isMeasurementActive(uint32_t sequence) const {
  return has_active_measurement_ && active_sequence_ == sequence;
}

bool ResultsManager::hasLatestResult() const {
  return has_latest_result_;
}

const CompletedResult &ResultsManager::latestResult() const {
  return latest_result_;
}

}  // namespace Timing
