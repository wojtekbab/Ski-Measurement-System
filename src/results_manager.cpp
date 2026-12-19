#include "results_manager.h"

#include <Preferences.h>
#include <string.h>

namespace Timing {
namespace {

constexpr uint32_t k_history_magic = 0x534B4954;
constexpr uint32_t k_history_version = 1;
constexpr char k_preferences_namespace[] = "ski_timer";
constexpr char k_history_key[] = "history";

struct PersistedHistory {
  uint32_t magic;
  uint32_t version;
  uint32_t count;
  uint32_t next_index;
  CompletedResult results[k_max_results];
};

static_assert(sizeof(PersistedHistory) == 1616,
              "Unexpected persisted history storage layout.");
static_assert(sizeof(CompletedResult) == 16,
              "Unexpected completed result storage layout.");

}  // namespace

bool ResultsManager::begin() {
  has_session_result_ = false;
  Preferences preferences;
  if (!preferences.begin(k_preferences_namespace, true)) {
    storage_healthy_ = false;
    return false;
  }

  const size_t stored_size = preferences.getBytesLength(k_history_key);
  if (stored_size == 0) {
    preferences.end();
    return true;
  }

  PersistedHistory history{};
  const size_t bytes_read =
      stored_size == sizeof(history)
          ? preferences.getBytes(k_history_key, &history, sizeof(history))
          : 0;
  preferences.end();

  if (bytes_read != sizeof(history) ||
      history.magic != k_history_magic ||
      history.version != k_history_version ||
      history.count > k_max_results ||
      history.next_index == 0) {
    storage_healthy_ = false;
    return false;
  }

  for (size_t i = 0; i < history.count; ++i) {
    if (history.results[i].index == 0) {
      storage_healthy_ = false;
      return false;
    }
  }

  result_count_ = history.count;
  next_index_ = history.next_index;
  memcpy(results_, history.results, result_count_ * sizeof(results_[0]));
  return true;
}

void ResultsManager::beginMeasurement(uint32_t sequence) {
  active_sequence_ = sequence;
  active_index_ = next_index_ == 0 ? 1 : next_index_;
  has_active_measurement_ = true;
}

void ResultsManager::cancelMeasurement(uint32_t sequence) {
  if (isMeasurementActive(sequence)) {
    active_sequence_ = 0;
    active_index_ = 0;
    has_active_measurement_ = false;
  }
}

CompletionStatus ResultsManager::completeMeasurement(
    uint32_t sequence, uint32_t elapsed_us, uint32_t start_elapsed_us,
    uint32_t finish_elapsed_us) {
  if (!isMeasurementActive(sequence)) {
    return CompletionStatus::NotActive;
  }

  const CompletedResult result{active_index_, elapsed_us, start_elapsed_us,
                               finish_elapsed_us};
  if (result_count_ == k_max_results) {
    for (size_t i = 1; i < result_count_; ++i) {
      results_[i - 1] = results_[i];
    }
    --result_count_;
  }
  results_[result_count_++] = result;
  next_index_ = active_index_ + 1;
  if (next_index_ == 0) {
    next_index_ = 1;
  }
  has_active_measurement_ = false;
  active_sequence_ = 0;
  active_index_ = 0;
  has_session_result_ = true;

  if (!persistHistory(results_, result_count_, next_index_)) {
    storage_healthy_ = false;
    return CompletionStatus::StorageError;
  }

  storage_healthy_ = true;
  return CompletionStatus::Stored;
}

bool ResultsManager::isMeasurementActive(uint32_t sequence) const {
  return has_active_measurement_ && active_sequence_ == sequence;
}

bool ResultsManager::hasActiveMeasurement() const {
  return has_active_measurement_;
}

uint32_t ResultsManager::activeSequence() const {
  return active_sequence_;
}

uint32_t ResultsManager::activeIndex() const {
  return active_index_;
}

uint32_t ResultsManager::nextIndex() const {
  return next_index_;
}

bool ResultsManager::hasLatestResult() const {
  return result_count_ > 0;
}

bool ResultsManager::hasLatestResultThisSession() const {
  return has_session_result_ && result_count_ > 0;
}

const CompletedResult &ResultsManager::latestResult() const {
  return results_[result_count_ - 1];
}

size_t ResultsManager::resultCount() const {
  return result_count_;
}

const CompletedResult &ResultsManager::resultAt(size_t index) const {
  return results_[index];
}

bool ResultsManager::clearHistory() {
  if (!persistHistory(nullptr, 0, 1)) {
    storage_healthy_ = false;
    return false;
  }
  result_count_ = 0;
  next_index_ = 1;
  if (!has_active_measurement_) {
    active_sequence_ = 0;
    active_index_ = 0;
  }
  has_session_result_ = false;
  storage_healthy_ = true;
  return true;
}

bool ResultsManager::storageHealthy() const {
  return storage_healthy_;
}

bool ResultsManager::persistHistory(const CompletedResult *results,
                                    size_t count, uint32_t next_index) {
  PersistedHistory history{};
  history.magic = k_history_magic;
  history.version = k_history_version;
  history.count = static_cast<uint32_t>(count);
  history.next_index = next_index;
  if (count > 0) {
    memcpy(history.results, results, count * sizeof(history.results[0]));
  }

  Preferences preferences;
  if (!preferences.begin(k_preferences_namespace, false)) {
    return false;
  }

  const size_t bytes_written =
      preferences.putBytes(k_history_key, &history, sizeof(history));
  preferences.end();
  return bytes_written == sizeof(history);
}

}  // namespace Timing
