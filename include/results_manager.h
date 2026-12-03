#pragma once

#include <stdint.h>

namespace Timing {

struct CompletedResult {
  uint32_t sequence;
  uint32_t elapsed_us;
  uint32_t start_elapsed_us;
  uint32_t finish_elapsed_us;
};

class ResultsManager {
 public:
  void beginMeasurement(uint32_t sequence);
  bool completeMeasurement(uint32_t sequence, uint32_t elapsed_us,
                           uint32_t start_elapsed_us,
                           uint32_t finish_elapsed_us);
  bool isMeasurementActive(uint32_t sequence) const;
  bool hasLatestResult() const;
  const CompletedResult &latestResult() const;

 private:
  bool has_active_measurement_ = false;
  uint32_t active_sequence_ = 0;
  bool has_latest_result_ = false;
  CompletedResult latest_result_{};
};

}  // namespace Timing
