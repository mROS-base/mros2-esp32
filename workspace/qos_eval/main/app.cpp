/* mros2 Step 7: Full QoS Deep Verification
 *
 * Checks the QoS implementation of mros2 and embeddedRTPS on the board,
 * using only publish() results and the RTPS writer/reader counters:
 * 1. Reliability (RELIABLE or BEST_EFFORT) + VOLATILE + KEEP_LAST(5)
 * 2. Deadline missed on the RTPS writer and reader (Reliable only)
 * 3. Lifespan set on the reply reader (Reliable only; not checked here)
 * 4. Liveliness lease state (Reliable only)
 * 5. KEEP_LAST history under a publish burst, and rejection at max_bytes
 * 6. Bidirectional communication (ESP32 <-> ROS 2)
 * 7. Per-phase publish rate and round-trip latency
 *
 * Build with MROS2_QOS_MODE=best_effort for the Best Effort run.
 */

#include "mros2.h"
#include "mros2-platform.h"
#include "std_msgs/msg/string.hpp"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>

#ifndef MROS2_QOS_HISTORY_DEPTH
#define MROS2_QOS_HISTORY_DEPTH 5
#endif
#ifndef MROS2_RTPS_HISTORY_CAPACITY
#define MROS2_RTPS_HISTORY_CAPACITY 10
#endif
#ifndef MROS2_RTPS_HEARTBEAT_PERIOD_MS
#define MROS2_RTPS_HEARTBEAT_PERIOD_MS 4000
#endif
#ifndef MROS2_RTPS_ACKNACK_SEQUENCE_RESPONSE_BUDGET
#define MROS2_RTPS_ACKNACK_SEQUENCE_RESPONSE_BUDGET 4
#endif
#ifndef MROS2_QOS_RESOURCE_MAX_SAMPLES
#define MROS2_QOS_RESOURCE_MAX_SAMPLES MROS2_RTPS_HISTORY_CAPACITY
#endif
#ifndef MROS2_QOS_RESOURCE_MAX_BYTES
#define MROS2_QOS_RESOURCE_MAX_BYTES 12288
#endif

static_assert(MROS2_QOS_HISTORY_DEPTH > 0,
              "MROS2_QOS_HISTORY_DEPTH must be positive");
static_assert(MROS2_QOS_HISTORY_DEPTH <= MROS2_RTPS_HISTORY_CAPACITY,
              "Runtime history depth exceeds RTPS history capacity");
static_assert(MROS2_QOS_RESOURCE_MAX_SAMPLES <= MROS2_RTPS_HISTORY_CAPACITY,
              "Sample resource limit must not exceed RTPS history capacity");
static_assert(MROS2_RTPS_ACKNACK_SEQUENCE_RESPONSE_BUDGET > 0 &&
                  MROS2_RTPS_ACKNACK_SEQUENCE_RESPONSE_BUDGET <= 32,
              "ACKNACK sequence-response budget must be in 1..32");

static constexpr uint32_t kHistoryDepth = MROS2_QOS_HISTORY_DEPTH;
static constexpr uint32_t kHistoryCapacity = MROS2_RTPS_HISTORY_CAPACITY;
static constexpr uint32_t kHeartbeatPeriodMs =
    MROS2_RTPS_HEARTBEAT_PERIOD_MS;
static constexpr uint32_t kAckNackSequenceBudget =
    MROS2_RTPS_ACKNACK_SEQUENCE_RESPONSE_BUDGET;
static constexpr uint32_t kResourceMaxSamples =
    MROS2_QOS_RESOURCE_MAX_SAMPLES;
static constexpr uint32_t kResourceMaxBytes = MROS2_QOS_RESOURCE_MAX_BYTES;

// Most ESP32-S3 dev boards place the built-in addressable RGB LED on GPIO48.
// Clear it at boot so the hardware validation workflow is not distracted by the bright white LED.
static void turn_off_onboard_rgb()
{
  constexpr gpio_num_t rgb_gpio = GPIO_NUM_48;
  constexpr uint32_t rmt_resolution_hz = 10 * 1000 * 1000;  // 0.1 us ticks

  rmt_channel_handle_t channel = nullptr;
  rmt_tx_channel_config_t channel_config = {};
  channel_config.gpio_num = rgb_gpio;
  channel_config.clk_src = RMT_CLK_SRC_DEFAULT;
  channel_config.resolution_hz = rmt_resolution_hz;
  channel_config.mem_block_symbols = 64;
  channel_config.trans_queue_depth = 1;

  if (rmt_new_tx_channel(&channel_config, &channel) == ESP_OK) {
    rmt_encoder_handle_t encoder = nullptr;
    rmt_copy_encoder_config_t encoder_config = {};

    if (rmt_new_copy_encoder(&encoder_config, &encoder) == ESP_OK) {
      rmt_symbol_word_t off_symbols[24] = {};
      for (auto &symbol : off_symbols) {
        // WS2812/SK6812 logical 0: high ~0.3 us, low ~0.9 us.
        symbol.level0 = 1;
        symbol.duration0 = 3;
        symbol.level1 = 0;
        symbol.duration1 = 9;
      }

      rmt_enable(channel);
      rmt_transmit_config_t tx_config = {};
      tx_config.loop_count = 0;
      rmt_transmit(channel, encoder, off_symbols, sizeof(off_symbols), &tx_config);
      rmt_tx_wait_all_done(channel, 100);
      rmt_del_encoder(encoder);
    }
    rmt_disable(channel);
    rmt_del_channel(channel);
  }

  gpio_reset_pin(rgb_gpio);
  gpio_set_direction(rgb_gpio, GPIO_MODE_OUTPUT);
  gpio_set_level(rgb_gpio, 0);
}

static void delay_ms(uint32_t ms)
{
  // The local CMSIS shim takes milliseconds and converts them to FreeRTOS ticks.
  // Calling vTaskDelay(pdMS_TO_TICKS(ms)) here can be macro-expanded to
  // osDelay(ticks), which shortens waits on 100 Hz FreeRTOS builds.
  osDelay(ms);
}

static constexpr uint32_t ENDPOINT_MATCH_TIMEOUT_MS = 120000;
static constexpr uint32_t kDeadlineMs = 100;
static constexpr uint32_t kLifespanMs = 2000;
static constexpr uint32_t kLivelinessLeaseMs = 3000;
// Range of max_bytes for which Phase E can fill the history on the board.
static constexpr uint32_t kMinLimitTestBytes = 1024;
static constexpr uint32_t kMaxLimitTestBytes = 32768;
static constexpr uint32_t kNoMeasurement = std::numeric_limits<uint32_t>::max();

// Finite timing policies (deadline, lifespan, liveliness lease) are only
// implemented for Reliable endpoints; mros2 rejects them on Best Effort ones.
#ifdef MROS2_QOS_BEST_EFFORT
static constexpr rtps::ReliabilityKind_t kExperimentReliability =
    rtps::ReliabilityKind_t::BEST_EFFORT;
static constexpr const char *kExperimentReliabilityName = "BEST_EFFORT";
static constexpr bool kTimingPoliciesEnabled = false;
#else
static constexpr rtps::ReliabilityKind_t kExperimentReliability =
    rtps::ReliabilityKind_t::RELIABLE;
static constexpr const char *kExperimentReliabilityName = "RELIABLE";
static constexpr bool kTimingPoliciesEnabled = true;
#endif

// ============================================================
// Measurement state
// ============================================================

struct PerfStats {
  uint32_t rx_raw_count = 0;
  uint32_t rx_unique_count = 0;
  uint32_t rx_duplicate_count = 0;
  uint32_t rx_malformed_count = 0;
  uint32_t rx_pre_measurement_count = 0;
  uint32_t rx_tracker_overflow_count = 0;
  uint32_t min_latency_us = 0xFFFFFFFF;
  uint32_t max_latency_us = 0;
  uint64_t total_latency_us = 0;
  uint32_t latency_samples = 0;
};

class SequenceTracker {
  static constexpr uint32_t kCapacity = 128;
  uint32_t values_[kCapacity] = {};
  uint32_t count_ = 0;

public:
  enum class Result { unique, duplicate, overflow };

  Result record(uint32_t sequence) {
    for (uint32_t i = 0; i < count_; ++i) {
      if (values_[i] == sequence) return Result::duplicate;
    }
    if (count_ >= kCapacity) return Result::overflow;
    values_[count_++] = sequence;
    return Result::unique;
  }
};

// Publish statistics of one phase: the count and the time span always cover
// the same messages, so the rate is not mixed across phases.
struct PhaseTx {
  const char *name;
  uint32_t attempts = 0;
  uint32_t accepted = 0;
  uint64_t first_us = 0;
  uint64_t last_us = 0;

  explicit PhaseTx(const char *phase_name) : name(phase_name) {}

  void record(bool published, uint64_t tx_us) {
    attempts++;
    if (!published) return;
    accepted++;
    if (first_us == 0) first_us = tx_us;
    last_us = tx_us;
  }

  void report() const {
    if (attempts == 0) return;
    MROS2_INFO("  %s: publish accepted %u/%u", name, accepted, attempts);
    if (accepted > 1 && last_us > first_us) {
      const float span_s = (last_us - first_us) / 1000000.0f;
      MROS2_INFO("  %s: TX rate %.1f msg/s over %.2f s",
                 name, (accepted - 1) / span_s, span_s);
    }
  }
};

// The subscription callback runs on the RTPS receive path, concurrently with
// the verification thread. Every access to the measurement state below holds
// perf_mutex, so resets and snapshots never see a half-updated record.
static std::mutex perf_mutex;
static PerfStats perf;
static SequenceTracker reply_sequences;
static uint32_t measurement_sequence_start = kNoMeasurement;
static std::atomic<uint32_t> reply_count{0};

static void start_measurement(uint32_t first_sequence)
{
  std::lock_guard<std::mutex> lock(perf_mutex);
  perf = PerfStats{};
  measurement_sequence_start = first_sequence;
}

static PerfStats stop_measurement()
{
  std::lock_guard<std::mutex> lock(perf_mutex);
  measurement_sequence_start = kNoMeasurement;
  return perf;
}

// ============================================================
// Callbacks
// ============================================================

// Replies keep the request text, "<tag> #<sequence> T:<tx_us>", so the first
// '#' is the board's own sequence number (see echo_reply.py).
static bool parse_reply(const char *data, uint32_t *sequence, uint64_t *tx_us)
{
  const char *sequence_found = strchr(data, '#');
  if (!sequence_found) return false;
  char *sequence_end = nullptr;
  const unsigned long parsed = strtoul(sequence_found + 1, &sequence_end, 10);
  if (sequence_end == sequence_found + 1 ||
      parsed > std::numeric_limits<uint32_t>::max()) {
    return false;
  }
  *sequence = static_cast<uint32_t>(parsed);
  const char *ts_found = strstr(sequence_end, "T:");
  *tx_us = ts_found ? strtoull(ts_found + 2, nullptr, 10) : 0;
  return true;
}

// Caller holds perf_mutex. Returns the round-trip time, or 0 if unknown.
static uint32_t record_latency_locked(uint64_t now, uint64_t tx_us)
{
  if (tx_us == 0 || now <= tx_us) return 0;
  const uint32_t rtt_us = static_cast<uint32_t>(now - tx_us);
  if (rtt_us < perf.min_latency_us) perf.min_latency_us = rtt_us;
  if (rtt_us > perf.max_latency_us) perf.max_latency_us = rtt_us;
  perf.total_latency_us += rtt_us;
  perf.latency_samples++;
  return rtt_us;
}

void subscription_callback(std_msgs::msg::String *msg)
{
  const uint64_t now = esp_timer_get_time();
  uint32_t sequence = 0;
  uint64_t tx_us = 0;
  const bool parsed = parse_reply(msg->data.c_str(), &sequence, &tx_us);
  uint32_t rtt_us = 0;

  {
    std::lock_guard<std::mutex> lock(perf_mutex);
    const bool measuring = measurement_sequence_start != kNoMeasurement;
    if (measuring) perf.rx_raw_count++;
    if (!parsed) {
      if (measuring) perf.rx_malformed_count++;
      return;
    }
    const SequenceTracker::Result result = reply_sequences.record(sequence);
    if (result == SequenceTracker::Result::duplicate) {
      if (measuring) perf.rx_duplicate_count++;
      return;
    }
    if (result == SequenceTracker::Result::overflow) {
      if (measuring) perf.rx_tracker_overflow_count++;
      return;
    }
    if (measuring && sequence < measurement_sequence_start) {
      perf.rx_pre_measurement_count++;
    } else if (measuring) {
      perf.rx_unique_count++;
      rtt_us = record_latency_locked(now, tx_us);
    }
  }

  if (rtt_us > 0) {
    MROS2_INFO("RTT_SAMPLE seq=%u rtt_us=%u", sequence, rtt_us);
  }
  const uint32_t replies = ++reply_count;
  if (replies <= 3 || replies % 10 == 0) {
    MROS2_INFO("[ROS2 -> ESP32] Echo reply received #%u: %s",
               replies, msg->data.c_str());
  }
}

// ============================================================
// Verification phases
// ============================================================

static mros2::Publisher *pub_ptr = nullptr;
static std::atomic<uint32_t> msg_count{0};

static bool publish_tagged(const char *tag, uint64_t *tx_us,
                           uint32_t padding = 0)
{
  auto msg = std_msgs::msg::String();
  *tx_us = esp_timer_get_time();
  const uint32_t sequence = msg_count.fetch_add(1);
  msg.data = std::string(tag) + " #" + std::to_string(sequence) +
             " T:" + std::to_string(*tx_us);
  msg.data.append(padding, ' ');
  return pub_ptr->publish(msg);
}

static void publish_phase(PhaseTx &stats, const char *tag, int count,
                          uint32_t interval_ms)
{
  for (int i = 0; i < count; i++) {
    uint64_t tx_us = 0;
    // Two statements: tx_us must be read after publish_tagged() sets it.
    const bool published = publish_tagged(tag, &tx_us);
    stats.record(published, tx_us);
    delay_ms(interval_ms);
  }
}

static bool warm_up()
{
  MROS2_INFO("\n=== Warm-up: Confirm Bidirectional Echo Path ===");
  const uint32_t target = reply_count.load() + 3;
  for (int i = 0; i < 40 && reply_count.load() < target; i++) {
    uint64_t tx_us = 0;
    publish_tagged("[WARMUP]", &tx_us);
    delay_ms(500);
  }
  return reply_count.load() >= target;
}

// Deadline: both directions are checked by embeddedRTPS's QoS monitor. The
// writer misses its offered deadline when the board stops publishing, and
// the reader misses its requested deadline when the replies stop.
static bool deadline_phase(PhaseTx &resume_stats)
{
  MROS2_INFO("\n=== Phase B: Deadline (RTPS writer and reader) ===");
  if (!kTimingPoliciesEnabled) {
    MROS2_INFO("  Skipped: finite deadline is Reliable only");
    return true;
  }
  const uint32_t writer_before = mros2::publisher_deadline_missed_count();
  const uint32_t reader_before = mros2::subscriber_deadline_missed_count();
  MROS2_INFO("  Pausing publish for %ums (deadline=%ums)...",
             5 * kDeadlineMs, kDeadlineMs);
  delay_ms(5 * kDeadlineMs);
  const uint32_t writer_missed =
      mros2::publisher_deadline_missed_count() - writer_before;
  const uint32_t reader_missed =
      mros2::subscriber_deadline_missed_count() - reader_before;
  const bool passed = writer_missed > 0 && reader_missed > 0;
  MROS2_INFO("  Writer deadline missed during pause: %u", writer_missed);
  MROS2_INFO("  Reader deadline missed during pause: %u", reader_missed);
  MROS2_INFO("  Deadline check %s", passed ? "PASSED" : "FAILED");

  MROS2_INFO("  Resuming publish...");
  publish_phase(resume_stats, "[DEADLINE_RESUME]", 10, kDeadlineMs);
  delay_ms(1000);
  return passed;
}

// Liveliness: the result is the lease state now, kept current by the QoS
// monitor, not whether a reply was seen earlier in the run.
static bool liveliness_phase()
{
  MROS2_INFO("\n=== Phase C: Liveliness Lease ===");
  if (!kTimingPoliciesEnabled) {
    MROS2_INFO("  Skipped: finite liveliness lease is Reliable only");
    return true;
  }
  const bool alive = mros2::subscriber_writer_alive();
  MROS2_INFO("  ROS 2 writer lease (%ums): %s", kLivelinessLeaseMs,
             alive ? "ALIVE" : "NOT ALIVE");
  MROS2_INFO("  Liveliness lost/recovered so far: %u/%u",
             mros2::subscriber_liveliness_lost_count(),
             mros2::subscriber_liveliness_recovered_count());
  MROS2_INFO("  Liveliness check %s", alive ? "PASSED" : "FAILED");
  return alive;
}

// History: a burst with no application gate. KEEP_LAST keeps the history
// within the depth, so nothing may be rejected.
static bool history_phase(PhaseTx &stats)
{
  MROS2_INFO("\n=== Phase D: KEEP_LAST History (burst) ===");
  const uint32_t reject_before = mros2::publisher_resource_reject_count();
  uint32_t max_count = 0;
  uint32_t max_bytes = 0;
  for (int i = 0; i < 40; i++) {
    uint64_t tx_us = 0;
    const bool published = publish_tagged("[RESOURCE]", &tx_us);
    stats.record(published, tx_us);
    const uint32_t count = mros2::publisher_history_count();
    const uint32_t bytes = mros2::publisher_history_bytes();
    if (count > max_count) max_count = count;
    if (bytes > max_bytes) max_bytes = bytes;
    delay_ms(10);
  }
  const uint32_t depth = mros2::publisher_history_depth();
  const uint32_t publish_rejected = stats.attempts - stats.accepted;
  const uint32_t writer_rejected =
      mros2::publisher_resource_reject_count() - reject_before;
  const bool passed = publish_rejected == 0 && writer_rejected == 0 &&
                      depth > 0 && max_count <= depth &&
                      max_bytes <= kResourceMaxBytes;
  MROS2_INFO("  publish() rejected: %u", publish_rejected);
  MROS2_INFO("  Writer resource reject count during burst: %u",
             writer_rejected);
  MROS2_INFO("  Peak history: %u/%u samples, %u/%u bytes",
             max_count, depth, max_bytes, kResourceMaxBytes);
  MROS2_INFO("  History check %s", passed ? "PASSED" : "FAILED");
  return passed;
}

// Resource limits: hold transmission so that samples stay in the writer
// history. One sample of 60% of max_bytes fits, a second one of the same size
// does not, and a small one fits again after the rejection.
static bool resource_limit_phase()
{
  MROS2_INFO("\n=== Phase E: Resource Limits (max_bytes=%u) ===",
             kResourceMaxBytes);
  if (kHistoryDepth < 2 || kResourceMaxBytes < kMinLimitTestBytes ||
      kResourceMaxBytes > kMaxLimitTestBytes) {
    MROS2_INFO("  Skipped: needs depth >= 2 and max_bytes in %u..%u",
               kMinLimitTestBytes, kMaxLimitTestBytes);
    return true;
  }
  const uint32_t padding = kResourceMaxBytes / 5 * 3;
  const uint32_t reject_before = mros2::publisher_resource_reject_count();
  uint64_t tx_us = 0;

  mros2::publisher_set_transmission_held(true);
  const bool first = publish_tagged("[LIMIT]", &tx_us, padding);
  const uint32_t bytes_before = mros2::publisher_history_bytes();
  const bool second = publish_tagged("[LIMIT]", &tx_us, padding);
  const uint32_t bytes_after = mros2::publisher_history_bytes();
  const uint32_t writer_rejected =
      mros2::publisher_resource_reject_count() - reject_before;
  const bool small = publish_tagged("[LIMIT]", &tx_us);
  mros2::publisher_set_transmission_held(false);

  const bool passed = first && !second && small && writer_rejected == 1 &&
                      bytes_before >= padding && bytes_after == bytes_before;
  MROS2_INFO("  First sample (60%% of the limit): %s, history %u bytes",
             first ? "accepted" : "rejected", bytes_before);
  MROS2_INFO("  Second sample (120%% in total): %s, history %u bytes",
             second ? "accepted" : "rejected", bytes_after);
  MROS2_INFO("  Small sample after the rejection: %s",
             small ? "accepted" : "rejected");
  MROS2_INFO("  Writer resource reject count: %u (expected 1)",
             writer_rejected);
  MROS2_INFO("  Resource limit check %s", passed ? "PASSED" : "FAILED");
  return passed;
}

static void report_results(const PerfStats &s, const PhaseTx &baseline,
                           const PhaseTx &resume, const PhaseTx &burst,
                           uint32_t failures, uint32_t warnings)
{
  MROS2_INFO("\n============================================");
  MROS2_INFO("  DEEP VERIFICATION RESULTS (%s)", kExperimentReliabilityName);
  MROS2_INFO("============================================");
  MROS2_INFO("RTPS QoS State:");
  MROS2_INFO("  History cache: %u/%u samples, %u bytes",
             mros2::publisher_history_count(),
             mros2::publisher_history_depth(),
             mros2::publisher_history_bytes());
  MROS2_INFO("  Writer deadline missed count: %u",
             mros2::publisher_deadline_missed_count());
  MROS2_INFO("  Writer lifespan drop count: %u",
             mros2::publisher_lifespan_drop_count());
  MROS2_INFO("  Writer resource reject count: %u",
             mros2::publisher_resource_reject_count());
  MROS2_INFO("  Reader deadline missed count: %u",
             mros2::subscriber_deadline_missed_count());
  MROS2_INFO("  Reader received count: %u",
             mros2::subscriber_received_count());
  MROS2_INFO("  Reader accepted-before-match count: %u",
             mros2::subscriber_accepted_before_match_count());
  MROS2_INFO("  Reader out-of-order drop count: %u",
             mros2::subscriber_out_of_order_drop_count());
  MROS2_INFO("  Reader unmatched-writer drop count: %u",
             mros2::subscriber_unmatched_writer_drop_count());
  MROS2_INFO("  Reader liveliness lost count: %u",
             mros2::subscriber_liveliness_lost_count());
  MROS2_INFO("  Reader liveliness recovered count: %u",
             mros2::subscriber_liveliness_recovered_count());
  MROS2_INFO("Performance (per phase):");
  baseline.report();
  resume.report();
  burst.report();
  MROS2_INFO("  RX unique replies: %u", s.rx_unique_count);
  MROS2_INFO("  RX raw observations: %u", s.rx_raw_count);
  MROS2_INFO("  RX duplicate replies: %u", s.rx_duplicate_count);
  MROS2_INFO("  RX malformed replies: %u", s.rx_malformed_count);
  MROS2_INFO("  RX pre-measurement replies: %u", s.rx_pre_measurement_count);
  MROS2_INFO("  RX sequence tracker overflow: %u", s.rx_tracker_overflow_count);
  if (s.latency_samples > 0) {
    MROS2_INFO("  Latency (round-trip):");
    MROS2_INFO("    Min: %u us", s.min_latency_us);
    MROS2_INFO("    Max: %u us", s.max_latency_us);
    MROS2_INFO("    Avg: %u us",
               (uint32_t)(s.total_latency_us / s.latency_samples));
    MROS2_INFO("    Samples: %u", s.latency_samples);
  } else {
    MROS2_INFO("  Latency: no echo replies received");
  }
  MROS2_INFO("Memory: %u bytes free", esp_get_free_heap_size());
  MROS2_INFO("QOS_EVAL mode=%s failures=%u warnings=%u",
             kExperimentReliabilityName, failures, warnings);
  MROS2_INFO("============================================");
}

static void verify_thread_main(void *)
{
  if (!warm_up()) {
    MROS2_ERROR("  VALIDATION NOT READY: warm-up failed; reset ESP32 or rerun preflight.");
    MROS2_ERROR("  Formal QoS phases are stopped to avoid a misleading result.");
    osDelay(osWaitForever);
  }
  MROS2_INFO("  Warm-up reply confirmed: ROS2 host received ESP32 data and replied.");
  start_measurement(msg_count.load());
  reply_count = 0;

  PhaseTx baseline("Phase A baseline");
  PhaseTx resume("Phase B resume");
  PhaseTx burst("Phase D burst");
  uint32_t failures = 0;
  uint32_t warnings = 0;

  MROS2_INFO("\n=== Phase A: Baseline (20 msgs @ 100ms) ===");
  publish_phase(baseline, "[BASELINE]", 20, 100);
  if (baseline.accepted != baseline.attempts) failures++;
  MROS2_INFO("  TX done. Waiting for replies...");
  delay_ms(1500);

  if (!deadline_phase(resume)) failures++;
  if (!liveliness_phase()) failures++;
  if (!history_phase(burst)) failures++;

  MROS2_INFO("  Waiting for ROS2 echo replies...");
  delay_ms(7000);
  const PerfStats snapshot = stop_measurement();
  // The warm-up confirmed the echo path, so no reply at all during the
  // measurement means the path broke. It is counted as a warning, so it shows
  // in the result line; Reliable also counts it as a failure, while Best
  // Effort may lose some replies.
  if (snapshot.rx_unique_count == 0) {
    MROS2_WARN("  No echo replies received during the measurement");
    warnings++;
    if (kExperimentReliability == rtps::ReliabilityKind_t::RELIABLE) {
      failures++;
    }
  }
  // After the snapshot: its large samples are not part of the measurement.
  if (!resource_limit_phase()) failures++;
  report_results(snapshot, baseline, resume, burst, failures, warnings);

  MROS2_INFO("=== Receive Path Statistics ===");
  mros2::printRxStats();
  MROS2_INFO("All phases complete.");

  // shutdown() waits for running subscription callbacks to finish.
  MROS2_INFO("Testing shutdown() API...");
  mros2::shutdown();
  MROS2_INFO("shutdown() returned successfully - API works.");
  osDelay(osWaitForever);
}

// ============================================================
// Main
// ============================================================

extern "C" void app_main(void)
{
  turn_off_onboard_rgb();

  printf("\n\n");
  printf("============================================\n");
  printf("  Step 7: Full QoS Deep Verification\n");
  printf("============================================\n");
  printf("QoS Policies:\n");
  printf("  1. Reliability: %s uplink, %s reply path\n",
         kExperimentReliabilityName, kExperimentReliabilityName);
  printf("  2. Durability : VOLATILE\n");
  printf("  3. History    : KEEP_LAST(%u)\n", kHistoryDepth);
  if (kTimingPoliciesEnabled) {
    printf("  4. Deadline   : %ums (writer offers, reader requests)\n", kDeadlineMs);
    printf("  5. Lifespan   : %ums (reply reader)\n", kLifespanMs);
    printf("  6. Liveliness : AUTOMATIC (lease=%ums)\n", kLivelinessLeaseMs);
  } else {
    printf("  4-6. Deadline, lifespan, liveliness lease: infinite (Best Effort)\n");
  }
  printf("  7. Resources  : %u samples, %u bytes\n",
         kResourceMaxSamples, kResourceMaxBytes);
  printf("  Mechanism    : capacity=%u, heartbeat=%ums, acknack_budget=%u\n",
         kHistoryCapacity, kHeartbeatPeriodMs, kAckNackSequenceBudget);
  printf("============================================\n\n");

  /* Phase 1: Network + Init */
  MROS2_INFO("[Phase 1] Connecting to network...");
  if (!mros2_platform_network_connect()) {
    MROS2_ERROR("Network failed!");
    return;
  }
  MROS2_INFO("  Network OK");

  mros2::init(0, NULL);
  mros2::Node node = mros2::Node::create_node("mros2_step7_node");
  MROS2_INFO("  mROS2 node created");

  /* Phase 2: Create endpoints */
  mros2::QoSProfile pub_qos;
  pub_qos.reliability = kExperimentReliability;
  pub_qos.durability = rtps::DurabilityKind_t::VOLATILE;
  pub_qos.history = mros2::HistoryKind::KEEP_LAST;
  pub_qos.depth = kHistoryDepth;
  pub_qos.max_samples = kResourceMaxSamples;
  pub_qos.max_bytes = kResourceMaxBytes;

  mros2::QoSProfile sub_qos = pub_qos;
  // Resource Limits apply to the publisher's history only: subscriptions
  // reject them, because a Reader keeps no history to enforce them on.
  sub_qos.max_samples = 0;
  sub_qos.max_bytes = 0;
  if (kTimingPoliciesEnabled) {
    // The board offers a 100 ms deadline on /qos_eval and requests 100 ms
    // on /qos_eval_reply; echo_reply.py offers the same, so both directions
    // match (check with `ros2 topic info --verbose`).
    pub_qos.deadline = mros2::Duration::from_ms(kDeadlineMs);
    sub_qos.deadline = mros2::Duration::from_ms(kDeadlineMs);
    sub_qos.lifespan = mros2::Duration::from_ms(kLifespanMs);
    sub_qos.liveliness = mros2::LivelinessKind::AUTOMATIC;
    sub_qos.liveliness_lease_duration =
        mros2::Duration::from_ms(kLivelinessLeaseMs);
  }

  static mros2::Publisher pub = node.create_publisher<std_msgs::msg::String>(
      "qos_eval", pub_qos);
  static mros2::Subscriber sub = node.create_subscription<std_msgs::msg::String>(
      "qos_eval_reply", sub_qos, subscription_callback);
  pub_ptr = &pub;
  MROS2_INFO("  Publisher: /qos_eval");
  MROS2_INFO("  Subscriber: /qos_eval_reply");

  MROS2_INFO("  Waiting for endpoint discovery/matching...");
  uint32_t wait_ms = 0;
  while (!(mros2::publisher_matched() && mros2::subscriber_matched()) &&
         wait_ms < ENDPOINT_MATCH_TIMEOUT_MS) {
    delay_ms(100);
    wait_ms += 100;
  }
  MROS2_INFO("  Match state: publisher=%s subscriber=%s wait=%ums",
             mros2::publisher_matched() ? "yes" : "no",
             mros2::subscriber_matched() ? "yes" : "no",
             wait_ms);
  MROS2_INFO("  Settling DDS data path...");
  delay_ms(5000);

  /* Phase 3: Test execution */
  osThreadAttr_t attr = {};
  attr.name = "QoSVerifyThread";
  attr.stack_size = 8192;
  attr.priority = (osPriority_t)24;
  if (osThreadNew(verify_thread_main, NULL, &attr) == NULL) {
    MROS2_ERROR("failed to start QoSVerifyThread");
    return;
  }

  // Subscription callbacks run on the RTPS receive path and deadline and
  // liveliness are checked by embeddedRTPS's QoS monitor, so the main task
  // only has to stay alive. spin() does not return.
  mros2::spin();
}
