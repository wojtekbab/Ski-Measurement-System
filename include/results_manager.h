#pragma once

#include <stddef.h>
#include <stdint.h>

namespace Timing {

constexpr size_t k_max_results = 100;

struct CompletedResult {
  uint32_t index;
  uint32_t elapsed_us;
  uint32_t start_elapsed_us;
  uint32_t finish_elapsed_us;
};

enum class CompletionStatus {
  NotActive,
  Stored,
  StorageError,
};

class ResultsManager {
 public:
  bool begin();
  void beginMeasurement(uint32_t sequence);
  void cancelMeasurement(uint32_t sequence);
  CompletionStatus completeMeasurement(uint32_t sequence, uint32_t elapsed_us,
                                       uint32_t start_elapsed_us,
                                       uint32_t finish_elapsed_us);
  bool isMeasurementActive(uint32_t sequence) const;
  bool hasActiveMeasurement() const;
  uint32_t activeSequence() const;
  uint32_t activeIndex() const;
  uint32_t nextIndex() const;
  bool hasLatestResult() const;
  bool hasLatestResultThisSession() const;
  const CompletedResult &latestResult() const;
  size_t resultCount() const;
  const CompletedResult &resultAt(size_t index) const;
  bool clearHistory();
  bool storageHealthy() const;

 private:
  bool persistHistory(const CompletedResult *results, size_t count,
                      uint32_t next_index);

  bool has_active_measurement_ = false;
  uint32_t active_sequence_ = 0;
  uint32_t active_index_ = 0;
  bool has_session_result_ = false;
  bool storage_healthy_ = true;
  uint32_t next_index_ = 1;
  size_t result_count_ = 0;
  CompletedResult results_[k_max_results]{};
};

}  // namespace Timing
