/* Smoke test: every predefined QoSProfile can create a publisher with the
 * default ESP32 configuration (platform/rtps/config.h). create_publisher()
 * rejects a profile that QoSPolicy::validation_error() refuses for the RTPS
 * history the writer would use, and then restarts the board. */

#include <cstdio>

#include "rtps/config.h"
#include "mros2/qos.h"

namespace
{

int total = 0;
int failed = 0;

void check(bool condition, const char *label, const char *detail = nullptr)
{
  ++total;
  if (!condition) {
    ++failed;
  }
  std::printf("[%s] %s%s%s\n", condition ? "PASS" : "FAIL", label,
              detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
}

// What create_publisher() checks before it creates the writer.
const char *publisherError(const mros2::QoSProfile &qos,
                           uint32_t statefulCapacity,
                           uint32_t statelessCapacity)
{
  return mros2::QoSPolicy::validation_error(
      qos, mros2::QoSPolicy::writer_history_capacity(qos, statefulCapacity,
                                                     statelessCapacity));
}

struct Preset
{
  const char *name;
  mros2::QoSProfile qos;
};

} // namespace

int main()
{
  using mros2::QoSProfile;
  const Preset presets[] = {
      {"QoSProfile()", QoSProfile()},
      {"QoSProfile(10)", QoSProfile(10)},
      {"project_default()", QoSProfile::project_default()},
      {"reliable()", QoSProfile::reliable()},
      {"parameters()", QoSProfile::parameters()},
      {"best_effort()", QoSProfile::best_effort()},
      {"sensor_data()", QoSProfile::sensor_data()},
  };

  std::printf("ESP32 default history: stateful %u, stateless %u\n",
              static_cast<unsigned>(rtps::Config::HISTORY_SIZE_STATEFUL),
              static_cast<unsigned>(rtps::Config::HISTORY_SIZE_STATELESS));
  for (const Preset &preset : presets) {
    const char *error =
        publisherError(preset.qos, rtps::Config::HISTORY_SIZE_STATEFUL,
                       rtps::Config::HISTORY_SIZE_STATELESS);
    check(error == nullptr, preset.name, error);
  }

  // The same check refuses best_effort() with the 2-sample stateless history
  // of mros2-esp32 v0.5.x, which is why that capacity was raised.
  check(publisherError(QoSProfile::best_effort(), 10, 2) != nullptr,
        "best_effort() is refused with a 2-sample stateless history");

  std::printf("%d/%d passed\n", total - failed, total);
  return failed == 0 ? 0 : 1;
}
