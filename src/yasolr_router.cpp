// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Copyright (C) Mathieu Carbou
 */
#include <yasolr.h>
#include <yasolr_boost_schedule.h>
#include <yasolr_zero_cross_frequency.h>

#include <nvs.h>
#include <freertos/semphr.h>
#include <string>

Mycila::Router router;
Mycila::Router::Output output1("Output 1", "output1");
Mycila::Router::Output output2("Output 2", "output2");

// ZCD
Mycila::PulseAnalyzer* pulseAnalyzer = nullptr;
static YaSolR::ZeroCrossFrequency zeroCrossFrequency;
static portMUX_TYPE zeroCrossFrequencyMux = portMUX_INITIALIZER_UNLOCKED;

// Internal dimmers
static Mycila::Dimmer* dimmer1 = nullptr;
static Mycila::Dimmer* dimmer2 = nullptr;

// Internal bypass relays
static Mycila::Relay* bypassRelay1 = nullptr;
static Mycila::Relay* bypassRelay2 = nullptr;

struct BoostHeatState {
  bool active = false;
  bool applied = false;
  bool protectAutoStop1 = false;
  bool protectAutoStop2 = false;
  bool scheduled = false;
  uint32_t scheduleWindow = 0;
  uint32_t startedAt = 0;
  uint32_t durationMs = 0;
};

static BoostHeatState boostHeatState;
static portMUX_TYPE boostHeatMux = portMUX_INITIALIZER_UNLOCKED;
static nvs_handle_t boostScheduleStorage = 0;
static SemaphoreHandle_t boostSchedulePersistenceMutex = nullptr;
static YaSolR::BoostScheduleCancellations boostScheduleCancellations;
static uint32_t boostScheduleRejectedWindow[2] = {};

static YaSolR::BoostScheduleWindow currentBoostScheduleWindow(time_t now) {
  if (!yasolr_lock_boost_schedule_config())
    return {};
  const bool enabled = config.get<bool>(KEY_BOOST_SCHEDULE_ENABLE);
  const bool enabled2 = config.get<bool>(KEY_BOOST_SCHEDULE2_ENABLE);
  const std::string start1 = config.getString(KEY_BOOST_SCHEDULE_START);
  const std::string end1 = config.getString(KEY_BOOST_SCHEDULE_END);
  const std::string start2 = config.getString(KEY_BOOST_SCHEDULE2_START);
  const std::string end2 = config.getString(KEY_BOOST_SCHEDULE2_END);
  yasolr_unlock_boost_schedule_config();
  return enabled ? YaSolR::boostScheduleWindows(now, start1.c_str(), end1.c_str(), start2.c_str(), end2.c_str(), enabled2)
                 : YaSolR::BoostScheduleWindow{};
}

static YaSolR::BoostScheduleWindow currentBoostScheduleWindow() {
  return currentBoostScheduleWindow(Mycila::Time::getUnixTime());
}

static size_t boostScheduleSlot(uint32_t window) {
  return (window & YaSolR::BOOST_SCHEDULE_SECOND_WINDOW) ? 1 : 0;
}

static void persistBoostScheduleCancellation(const YaSolR::BoostScheduleCancellations& state) {
  if (!boostScheduleStorage)
    return;
  esp_err_t result = nvs_set_u32(boostScheduleStorage, "cancel_day", state.first);
  if (result == ESP_OK)
    result = nvs_set_u32(boostScheduleStorage, "cancel2_day", state.second);
  if (result == ESP_OK)
    result = nvs_set_u32(boostScheduleStorage, "cancel_pending", state.pending ? 1 : 0);
  if (result == ESP_OK)
    result = nvs_commit(boostScheduleStorage);
  if (result != ESP_OK)
    ESP_LOGE(TAG, "Failed to persist Boost Heat schedule cancellation: %s", esp_err_to_name(result));
}

static void stopBoostHeat(bool suppressSchedule) {
  const bool enabled = suppressSchedule && config.get<bool>(KEY_BOOST_SCHEDULE_ENABLE);
  const time_t now = enabled ? Mycila::Time::getUnixTime() : 0;
  const YaSolR::BoostScheduleWindow window = enabled ? currentBoostScheduleWindow(now) : YaSolR::BoostScheduleWindow{};
  if (boostSchedulePersistenceMutex)
    xSemaphoreTake(boostSchedulePersistenceMutex, portMAX_DELAY);
  portENTER_CRITICAL(&boostHeatMux);
  uint32_t cancelled = window.id;
  if (!cancelled && enabled && boostHeatState.active && boostHeatState.scheduled)
    cancelled = boostHeatState.scheduleWindow;
  boostScheduleCancellations.cancel(cancelled);
  const bool pending = !cancelled && enabled && !now;
  if (pending)
    boostScheduleCancellations.pending = true;
  const YaSolR::BoostScheduleCancellations cancellations = boostScheduleCancellations;
  boostHeatState.active = false;
  portEXIT_CRITICAL(&boostHeatMux);

  if (cancelled || pending)
    persistBoostScheduleCancellation(cancellations);
  if (boostSchedulePersistenceMutex)
    xSemaphoreGive(boostSchedulePersistenceMutex);
}

static BoostHeatState getBoostHeatState() {
  portENTER_CRITICAL(&boostHeatMux);
  const BoostHeatState state = boostHeatState;
  portEXIT_CRITICAL(&boostHeatMux);
  return state;
}

static void setBoostHeatApplied(bool applied) {
  portENTER_CRITICAL(&boostHeatMux);
  boostHeatState.applied = applied;
  portEXIT_CRITICAL(&boostHeatMux);
}

static bool boostHeatOutputTemperatureReady(const Mycila::Router::Output& output, bool protectAutoStop) {
  const auto& temperature = output.temperature();
  if (!temperature.isPresent())
    return true;

  const float currentTemperature = temperature.get();
  if (output.config.dimmerTempLimit > 0 && currentTemperature >= output.config.dimmerTempLimit)
    return false;
  return !protectAutoStop || output.config.autoStopTemperature <= 0 ||
         currentTemperature < output.config.autoStopTemperature;
}

static bool boostHeatOutputReady(const Mycila::Router::Output& output, const char* dimmerType) {
  return output.isBypassRelayEnabled() ||
         (output.isDimmerEnabled() && (!yasolr_isZeroCrossDetectionRequired(dimmerType) || output.isDimmerOnline()));
}

static void applyAutoBypassSafely(Mycila::Router::Output& output, const char* dimmerType) {
  const bool dimmerPathUnavailable = !output.isBypassRelayEnabled() &&
                                    (!output.isDimmerEnabled() ||
                                     (yasolr_isZeroCrossDetectionRequired(dimmerType) && !output.isDimmerOnline()));
  if (!dimmerPathUnavailable) {
    output.applyAutoBypass();
    return;
  }

  const bool autoBypass = output.config.autoBypass;
  output.config.autoBypass = false;
  output.applyAutoBypass();
  output.config.autoBypass = autoBypass;
}

static bool boostHeatReady(const BoostHeatState& state) {
  if (router.isCalibrationRunning())
    return false;

  const bool output1Ready = boostHeatOutputReady(output1, config.getString(KEY_OUTPUT1_DIMMER));
  const bool output2Ready = boostHeatOutputReady(output2, config.getString(KEY_OUTPUT2_DIMMER));
  if (output1Ready && !boostHeatOutputTemperatureReady(output1, state.protectAutoStop1))
    return false;
  if (output2Ready && !boostHeatOutputTemperatureReady(output2, state.protectAutoStop2))
    return false;

  const bool relay1Ready = relay1 && relay1->isEnabled();
  const bool relay2Ready = relay2 && relay2->isEnabled();
  return output1Ready || output2Ready || relay1Ready || relay2Ready;
}

static bool startBoostHeat(bool scheduled, uint32_t windowId) {
  const BoostHeatState currentState = getBoostHeatState();
  if (currentState.active)
    return !scheduled;
  if (currentState.applied)
    return false;

  BoostHeatState state;
  state.protectAutoStop1 = output1.config.autoBypass;
  state.protectAutoStop2 = output2.config.autoBypass;
  state.scheduled = scheduled;
  state.scheduleWindow = windowId;
  if (!boostHeatReady(state))
    return false;

  state.startedAt = millis();
  state.durationMs = static_cast<uint32_t>(config.get<uint8_t>(KEY_BOOST_HEAT_DURATION)) * 60UL * 60UL * 1000UL;
  state.active = true;
  bool started = false;
  portENTER_CRITICAL(&boostHeatMux);
  if (!boostHeatState.active && !boostHeatState.applied &&
      (!scheduled || !boostScheduleCancellations.contains(windowId))) {
    boostHeatState = state;
    started = true;
  }
  portEXIT_CRITICAL(&boostHeatMux);
  return started;
}

static void updateBoostHeatSchedule() {
  const time_t now = config.get<bool>(KEY_BOOST_SCHEDULE_ENABLE) ? Mycila::Time::getUnixTime() : 0;
  const YaSolR::BoostScheduleWindow window = currentBoostScheduleWindow(now);
  bool resolvedPending = false;
  if (boostSchedulePersistenceMutex)
    xSemaphoreTake(boostSchedulePersistenceMutex, portMAX_DELAY);
  portENTER_CRITICAL(&boostHeatMux);
  if (now && boostScheduleCancellations.pending) {
    boostScheduleCancellations.resolve(window.id);
    resolvedPending = true;
  }
  const YaSolR::BoostScheduleCancellations cancellations = boostScheduleCancellations;
  portEXIT_CRITICAL(&boostHeatMux);
  if (resolvedPending)
    persistBoostScheduleCancellation(cancellations);
  if (boostSchedulePersistenceMutex)
    xSemaphoreGive(boostSchedulePersistenceMutex);
  const BoostHeatState state = getBoostHeatState();
  if (state.active && state.scheduled && window.id != state.scheduleWindow) {
    ESP_LOGI(TAG, "Boost Heat schedule ended or local time is unavailable");
    stopBoostHeat(!window.id && config.get<bool>(KEY_BOOST_SCHEDULE_ENABLE));
    return;
  }
  if (!window.id || state.active || state.applied || !boostScheduleStorage)
    return;

  portENTER_CRITICAL(&boostHeatMux);
  const size_t slot = boostScheduleSlot(window.id);
  const bool cancelled = boostScheduleCancellations.contains(window.id);
  portEXIT_CRITICAL(&boostHeatMux);
  if (!cancelled && boostScheduleRejectedWindow[slot] != window.id) {
    if (startBoostHeat(true, window.id)) {
      ESP_LOGI(TAG, "Scheduled Boost Heat started");
    } else if (!yasolr_is_boost_heat_controlling_outputs()) {
      boostScheduleRejectedWindow[slot] = window.id;
      ESP_LOGW(TAG, "Scheduled Boost Heat start rejected; it will not retry in this window");
    }
  }
}

static void applyBoostHeat() {
  output1.config.autoDimmer = false;
  output1.config.autoBypass = false;
  if (boostHeatOutputReady(output1, config.getString(KEY_OUTPUT1_DIMMER))) {
    output1.setBypassOn();
    output1.applyAutoBypass();
  } else {
    output1.setBypassOff();
    output1.applyAutoBypass();
  }

  output2.config.autoDimmer = false;
  output2.config.autoBypass = false;
  if (boostHeatOutputReady(output2, config.getString(KEY_OUTPUT2_DIMMER))) {
    output2.setBypassOn();
    output2.applyAutoBypass();
  } else {
    output2.setBypassOff();
    output2.applyAutoBypass();
  }

  if (relay1 && relay1->isEnabled())
    relay1->trySwitchRelay(true);
  if (relay2 && relay2->isEnabled())
    relay2->trySwitchRelay(true);
}

static void releaseBoostHeat() {
  output1.config.autoDimmer = false;
  output1.config.autoBypass = false;
  output1.setBypassOff();
  output1.config.autoDimmer = config.get<bool>(KEY_ENABLE_OUTPUT1_AUTO_DIMMER);
  output1.config.autoBypass = config.get<bool>(KEY_ENABLE_OUTPUT1_AUTO_BYPASS);
  applyAutoBypassSafely(output1, config.getString(KEY_OUTPUT1_DIMMER));

  output2.config.autoDimmer = false;
  output2.config.autoBypass = false;
  output2.setBypassOff();
  output2.config.autoDimmer = config.get<bool>(KEY_ENABLE_OUTPUT2_AUTO_DIMMER);
  output2.config.autoBypass = config.get<bool>(KEY_ENABLE_OUTPUT2_AUTO_BYPASS);
  applyAutoBypassSafely(output2, config.getString(KEY_OUTPUT2_DIMMER));

  if (relay1 && !relay1->isAutoRelayEnabled())
    relay1->trySwitchRelay(false);
  if (relay2 && !relay2->isAutoRelayEnabled())
    relay2->trySwitchRelay(false);
}

// tasks

static Mycila::Task calibrationTask("Calibration", []() { router.continueCalibration(); });

static Mycila::Task routerTask("Router", []() {
  updateBoostHeatSchedule();
  BoostHeatState state = getBoostHeatState();
  if (state.active) {
    if (router.isCalibrationRunning()) {
      ESP_LOGW(TAG, "Boost Heat stopped because router calibration started");
      stopBoostHeat(true);
    } else if (!state.scheduled && static_cast<uint32_t>(millis() - state.startedAt) >= state.durationMs) {
      ESP_LOGI(TAG, "Boost Heat duration elapsed");
      stopBoostHeat(false);
    } else if (!boostHeatReady(state)) {
      ESP_LOGW(TAG, "Boost Heat stopped because no safe output path is available or a local temperature limit was reached");
      stopBoostHeat(true);
    } else {
      setBoostHeatApplied(true);
      if (getBoostHeatState().active) {
        applyBoostHeat();
        if (getBoostHeatState().active)
          return;
      }
    }
  }

  state = getBoostHeatState();
  if (state.applied) {
    releaseBoostHeat();
    setBoostHeatApplied(false);
  }

  if (router.isCalibrationRunning())
    return;

  output1.applyBypassTimeout();
  output1.applyTemperatureLimit();
  applyAutoBypassSafely(output1, config.getString(KEY_OUTPUT1_DIMMER));

  output2.applyBypassTimeout();
  output2.applyTemperatureLimit();
  applyAutoBypassSafely(output2, config.getString(KEY_OUTPUT2_DIMMER));
});

static Mycila::Task frequencyMonitorTask("Frequency", []() {
  const float frequency = yasolr_frequency();
  const uint16_t semiPeriod = frequency > 0 ? 500000.0f / frequency : 0;

  if (semiPeriod) {
    // first update dimmer semi-period if changed before switching dimmers online
    if (Mycila::Dimmer::getSemiPeriod() != semiPeriod) {
      ESP_LOGI(TAG, "Updating dimmer semi-period to: %" PRIu16 " us", semiPeriod);
      Mycila::Dimmer::setSemiPeriod(semiPeriod);
    }

    if (dimmer1 && dimmer1->isEnabled() && !dimmer1->isOnline()) {
      ESP_LOGI(TAG, "Switch Output 1 Dimmer online");
      dimmer1->setOnline(true);
    }

    if (dimmer2 && dimmer2->isEnabled() && !dimmer2->isOnline()) {
      ESP_LOGI(TAG, "Switch Output 2 Dimmer online");
      dimmer2->setOnline(true);
    }

  } else {
    ESP_LOGW(TAG, "Unknown grid frequency!");

    if (dimmer1 && dimmer1->isEnabled() && dimmer1->isOnline()) {
      ESP_LOGW(TAG, "Switch Output 1 Dimmer offline");
      dimmer1->setOnline(false);
    }

    if (dimmer2 && dimmer2->isEnabled() && dimmer2->isOnline()) {
      ESP_LOGW(TAG, "Switch Output 2 Dimmer offline");
      dimmer2->setOnline(false);
    }

    // remove semi-period to avoid using wrong value
    if (Mycila::Dimmer::getSemiPeriod() != semiPeriod) {
      ESP_LOGI(TAG, "Updating dimmer semi-period to: %" PRIu16 " us", semiPeriod);
      Mycila::Dimmer::setSemiPeriod(semiPeriod);
    }
  }
});

// functions

bool yasolr_start_boost_heat() {
  return startBoostHeat(false, 0);
}

void yasolr_stop_boost_heat() {
  stopBoostHeat(true);
}

bool yasolr_is_boost_heat_active() {
  return getBoostHeatState().active;
}

bool yasolr_is_boost_heat_controlling_outputs() {
  const BoostHeatState state = getBoostHeatState();
  return state.active || state.applied;
}

uint32_t yasolr_boost_heat_remaining_seconds() {
  const BoostHeatState state = getBoostHeatState();
  if (!state.active)
    return 0;
  if (state.scheduled) {
    const YaSolR::BoostScheduleWindow window = currentBoostScheduleWindow();
    return window.id == state.scheduleWindow ? window.remainingSeconds : 0;
  }
  const uint32_t elapsed = static_cast<uint32_t>(millis() - state.startedAt);
  if (elapsed >= state.durationMs)
    return 0;
  return (state.durationMs - elapsed + 999UL) / 1000UL;
}

// these dimmers work with the Mycila::CycleStealingDimmer implementation
bool yasolr_isCycleStealingDimmer(const char* type) {
  return strcmp(type, YASOLR_DIMMER_ROBODYN_CYCLE_STEAL) == 0 ||
         strcmp(type, YASOLR_DIMMER_RANDOM_SSR_CYCLE_STEAL) == 0 ||
                strcmp(type, YASOLR_DIMMER_TRIAC_CYCLE_STEAL) == 0 ||
                strcmp(type, YASOLR_DIMMER_SYNC_SSR) == 0;
}

// these dimmers work with the Mycila::ThyristorDimmer implementation
bool yasolr_isThyristorDimmer(const char* type) {
  return strcmp(type, YASOLR_DIMMER_ROBODYN) == 0 ||
         strcmp(type, YASOLR_DIMMER_RANDOM_SSR) == 0 ||
         strcmp(type, YASOLR_DIMMER_TRIAC) == 0;
}

// these dimmers work with the Mycila::DACDimmer implementation
bool yasolr_isDacDimmer(const char* type) {
  return strcmp(type, YASOLR_DIMMER_LSA_GP8211S) == 0 ||
         strcmp(type, YASOLR_DIMMER_LSA_GP8403) == 0 ||
         strcmp(type, YASOLR_DIMMER_LSA_GP8413) == 0;
}

bool yasolr_isZeroCrossDetectionRequired(const char* type) {
  return strcmp(type, YASOLR_DIMMER_ROBODYN) == 0 ||
         strcmp(type, YASOLR_DIMMER_RANDOM_SSR) == 0 ||
         strcmp(type, YASOLR_DIMMER_TRIAC) == 0 ||
         strcmp(type, YASOLR_DIMMER_ROBODYN_CYCLE_STEAL) == 0 ||
         strcmp(type, YASOLR_DIMMER_RANDOM_SSR_CYCLE_STEAL) == 0 ||
  strcmp(type, YASOLR_DIMMER_TRIAC_CYCLE_STEAL) == 0 ||
  strcmp(type, YASOLR_DIMMER_SYNC_SSR) == 0;
}

static Mycila::Dimmer* createDimmer(uint8_t outputID, const char* keyType, const char* keyPin) {
  const char* type = config.getString(keyType);
  ESP_LOGI(TAG, "Initializing dimmer %s for output %d", type, outputID);

  if (yasolr_isThyristorDimmer(type)) {
    Mycila::ThyristorDimmer* thyristorDimmer = new Mycila::ThyristorDimmer();
    thyristorDimmer->setPin((gpio_num_t)config.get<int8_t>(keyPin));
    thyristorDimmer->enablePowerLUT(true);
    return thyristorDimmer;
  }

  if (yasolr_isDacDimmer(type)) {
    Wire.begin(config.get<int8_t>(KEY_PIN_I2C_SDA), config.get<int8_t>(KEY_PIN_I2C_SCL));
    Mycila::DFRobotDimmer* dfRobotDimmer = new Mycila::DFRobotDimmer();
    dfRobotDimmer->enablePowerLUT(true);
    dfRobotDimmer->setWire(Wire);
    dfRobotDimmer->setOutput(Mycila::DFRobotDimmer::Output::RANGE_0_10V);
    dfRobotDimmer->setChannel(outputID - 1);
    if (strcmp(type, YASOLR_DIMMER_LSA_GP8211S) == 0) {
      dfRobotDimmer->setSKU(Mycila::DFRobotDimmer::SKU::DFR1071_GP8211S);
      return dfRobotDimmer;
    }
    if (strcmp(type, YASOLR_DIMMER_LSA_GP8403) == 0) {
      dfRobotDimmer->setSKU(Mycila::DFRobotDimmer::SKU::DFR0971_GP8403);
      return dfRobotDimmer;
    }
    if (strcmp(type, YASOLR_DIMMER_LSA_GP8413) == 0) {
      dfRobotDimmer->setSKU(Mycila::DFRobotDimmer::SKU::DFR1073_GP8413);
      return dfRobotDimmer;
    }
    ESP_LOGE(TAG, "DFRobot Dimmer type not supported: %s", type);
    delete dfRobotDimmer;
    return new Mycila::Dimmer();
  }

  if (yasolr_isCycleStealingDimmer(type)) {
    Mycila::CycleStealingDimmer* csDimmer = new Mycila::CycleStealingDimmer();
    csDimmer->setPin((gpio_num_t)config.get<int8_t>(keyPin));
    return csDimmer;
  }

  ESP_LOGE(TAG, "Dimmer type not supported: %s", type);
  return new Mycila::Dimmer();
}

static Mycila::Relay* createBypassRelay(const char* keyType, const char* keyPin) {
  Mycila::Relay* relay = new Mycila::Relay();
  relay->begin(config.get<int8_t>(keyPin), config.isEqual(keyType, YASOLR_RELAY_NC) ? Mycila::RelayType::NC : Mycila::RelayType::NO);
  if (relay->isEnabled()) {
    relay->listen([](bool state) {
      ESP_LOGI(TAG, "Output Relay changed to %s", state ? "ON" : "OFF");
      if (mqttPublishTask)
        mqttPublishTask->requestEarlyRun();
    });
    return relay;
  } else {
    ESP_LOGE(TAG, "Bypass Relay failed to initialize!");
    delete relay;
    return nullptr;
  }
}

static void ARDUINO_ISR_ATTR onZeroCrossEdge(Mycila::PulseAnalyzer::Event event, void*) {
  if (event != Mycila::PulseAnalyzer::SIGNAL_RISING)
    return;
  const uint32_t now = micros();
  portENTER_CRITICAL_ISR(&zeroCrossFrequencyMux);
  zeroCrossFrequency.onRisingEdge(now);
  portEXIT_CRITICAL_ISR(&zeroCrossFrequencyMux);
}

float yasolr_zero_cross_frequency() {
  static constexpr float MICROS_PER_SECOND = 1000000.0f;
  static constexpr float SHORT_PULSES_PER_CYCLE = 2.0f;
  if (!pulseAnalyzer || !pulseAnalyzer->isOnline())
    return 0;
  const auto type = pulseAnalyzer->getType();
  portENTER_CRITICAL(&zeroCrossFrequencyMux);
  const uint32_t period = zeroCrossFrequency.period(micros());
  portEXIT_CRITICAL(&zeroCrossFrequencyMux);
  if (!period)
    return 0;
  switch (type) {
    case Mycila::PulseAnalyzer::TYPE_SHORT:
      return MICROS_PER_SECOND / (SHORT_PULSES_PER_CYCLE * period);
    case Mycila::PulseAnalyzer::TYPE_SEMI_PERIOD:
    case Mycila::PulseAnalyzer::TYPE_FULL_PERIOD:
      return MICROS_PER_SECOND / period;
    default:
      return 0;
  }
}

static void ARDUINO_ISR_ATTR onZeroCross(int16_t delayUntilZero, void* arg) {
#ifdef YASOLR_F1ATB_ESPNOW
  Mycila::ThyristorDimmer::setZeroCrossReady(true);
#endif
  Mycila::ThyristorDimmer::onZeroCross(delayUntilZero, arg);
  Mycila::CycleStealingDimmer::onZeroCross(delayUntilZero, arg);
}

static void configure_zcd() {
  if (yasolr_isZeroCrossDetectionRequired(config.getString(KEY_OUTPUT1_DIMMER)) ||
      yasolr_isZeroCrossDetectionRequired(config.getString(KEY_OUTPUT2_DIMMER))) {
    if (pulseAnalyzer == nullptr) {
      ESP_LOGI(TAG, "Enable ZCD Pulse Analyzer");
#ifdef YASOLR_F1ATB_ESPNOW
      Mycila::ThyristorDimmer::setZeroCrossReady(false);
#endif
      pulseAnalyzer = new Mycila::PulseAnalyzer();
      portENTER_CRITICAL(&zeroCrossFrequencyMux);
      zeroCrossFrequency.reset();
      portEXIT_CRITICAL(&zeroCrossFrequencyMux);
      pulseAnalyzer->setZeroCrossEventShift(YASOLR_ZC_EVENT_SHIFT_US);
      pulseAnalyzer->onEdge(onZeroCrossEdge);
      pulseAnalyzer->onZeroCross(onZeroCross);
      pulseAnalyzer->begin(config.get<int8_t>(KEY_PIN_ZCD));

      if (!pulseAnalyzer->isEnabled()) {
        ESP_LOGE(TAG, "ZCD Pulse Analyzer failed to initialize!");
        delete pulseAnalyzer;
        pulseAnalyzer = nullptr;
      }
    }

  } else {
    if (pulseAnalyzer != nullptr) {
      ESP_LOGI(TAG, "Disable ZCD Pulse Analyzer");
#ifdef YASOLR_F1ATB_ESPNOW
      Mycila::ThyristorDimmer::setZeroCrossReady(false);
#endif
      pulseAnalyzer->end();
      delete pulseAnalyzer;
      pulseAnalyzer = nullptr;
    }
  }
}

void yasolr_configure_output1_dimmer() {
  if (!config.isEmpty(KEY_OUTPUT1_DIMMER)) {
    ESP_LOGI(TAG, "Enable Output 1 Dimmer");
    Mycila::Dimmer* old_dimmer1 = dimmer1;
    if (old_dimmer1)
      old_dimmer1->end();
    dimmer1 = createDimmer(1, KEY_OUTPUT1_DIMMER, KEY_PIN_OUTPUT1_DIMMER);
    dimmer1->setDutyCycleMin(config.get<uint8_t>(KEY_OUTPUT1_DIMMER_MIN) / 100.0f);
    dimmer1->setDutyCycleMax(config.get<uint8_t>(KEY_OUTPUT1_DIMMER_MAX) / 100.0f);
    dimmer1->setDutyCycleLimit(config.get<uint8_t>(KEY_OUTPUT1_DIMMER_LIMIT) / 100.0f);
    dimmer1->begin();
    if (!dimmer1->isEnabled()) {
      ESP_LOGE(TAG, "Output 1 Dimmer failed to initialize!");
    } else {
      configure_zcd();
    }
    output1.setDimmer(dimmer1);
    delete old_dimmer1;
  } else {
    ESP_LOGI(TAG, "Disable Output 1 Dimmer");
    dimmer1->end();
  }
}

void yasolr_configure_output2_dimmer() {
  if (!config.isEmpty(KEY_OUTPUT2_DIMMER)) {
    ESP_LOGI(TAG, "Enable Output 2 Dimmer");
    Mycila::Dimmer* old_dimmer2 = dimmer2;
    if (old_dimmer2)
      old_dimmer2->end();
    dimmer2 = createDimmer(2, KEY_OUTPUT2_DIMMER, KEY_PIN_OUTPUT2_DIMMER);
    dimmer2->setDutyCycleMin(config.get<uint8_t>(KEY_OUTPUT2_DIMMER_MIN) / 100.0f);
    dimmer2->setDutyCycleMax(config.get<uint8_t>(KEY_OUTPUT2_DIMMER_MAX) / 100.0f);
    dimmer2->setDutyCycleLimit(config.get<uint8_t>(KEY_OUTPUT2_DIMMER_LIMIT) / 100.0f);
    dimmer2->begin();
    if (!dimmer2->isEnabled()) {
      ESP_LOGE(TAG, "Output 2 Dimmer failed to initialize!");
    } else {
      configure_zcd();
    }
    output2.setDimmer(dimmer2);
    delete old_dimmer2;
  } else {
    ESP_LOGI(TAG, "Disable Output 2 Dimmer");
    dimmer2->end();
  }
}

void yasolr_configure_output1_bypass_relay() {
  if (!config.isEmpty(KEY_OUTPUT1_RELAY)) {
    ESP_LOGI(TAG, "Enable Output 1 Bypass Relay");
    Mycila::Relay* old_relay1 = bypassRelay1;
    if (old_relay1)
      old_relay1->end();
    bypassRelay1 = createBypassRelay(KEY_OUTPUT1_RELAY, KEY_PIN_OUTPUT1_RELAY);
    output1.setBypassRelay(bypassRelay1);
    delete old_relay1;
  } else {
    output1.setBypassRelay(nullptr);
    if (bypassRelay1) {
      ESP_LOGI(TAG, "Disable Output 1 Bypass Relay");
      bypassRelay1->end();
      delete bypassRelay1;
      bypassRelay1 = nullptr;
    }
  }
}

void yasolr_configure_output2_bypass_relay() {
  if (!config.isEmpty(KEY_OUTPUT2_RELAY)) {
    ESP_LOGI(TAG, "Enable Output 2 Bypass Relay");
    Mycila::Relay* old_relay2 = bypassRelay2;
    if (old_relay2)
      old_relay2->end();
    bypassRelay2 = createBypassRelay(KEY_OUTPUT2_RELAY, KEY_PIN_OUTPUT2_RELAY);
    output2.setBypassRelay(bypassRelay2);
    delete old_relay2;
  } else {
    output2.setBypassRelay(nullptr);
    if (bypassRelay2) {
      ESP_LOGI(TAG, "Disable Output 2 Bypass Relay");
      bypassRelay2->end();
      delete bypassRelay2;
      bypassRelay2 = nullptr;
    }
  }
}

void yasolr_init_router() {
  ESP_LOGI(TAG, "Initialize router outputs");

  // outputs
  dimmer1 = new Mycila::Dimmer();
  dimmer2 = new Mycila::Dimmer();
  output1.setDimmer(dimmer1);
  output2.setDimmer(dimmer2);
  router.addOutput(output1);
  router.addOutput(output2);

  // configure output 1
  output1.setSource(config.getString(KEY_OUTPUT1_SOURCE));
  output1.config.autoBypass = config.get<bool>(KEY_ENABLE_OUTPUT1_AUTO_BYPASS);
  output1.config.autoDimmer = config.get<bool>(KEY_ENABLE_OUTPUT1_AUTO_DIMMER);
  output1.config.autoStartTemperature = config.get<uint8_t>(KEY_OUTPUT1_TEMPERATURE_START);
  output1.config.autoStartTime = config.getString(KEY_OUTPUT1_TIME_START);
  output1.config.autoStopTemperature = config.get<uint8_t>(KEY_OUTPUT1_TEMPERATURE_STOP);
  output1.config.autoStopTime = config.getString(KEY_OUTPUT1_TIME_STOP);
  output1.config.bypassTimeoutSec = config.get<uint16_t>(KEY_OUTPUT1_BYPASS_TIMEOUT);
  output1.config.calibratedResistance = config.get<float>(KEY_OUTPUT1_RESISTANCE);
  output1.config.dimmerTempLimit = config.get<uint8_t>(KEY_OUTPUT1_DIMMER_TEMP_LIMITER);
  output1.config.excessPowerMin = config.get<uint16_t>(KEY_OUTPUT1_EXCESS_MIN);
  output1.config.excessPowerLimiter = config.get<uint16_t>(KEY_OUTPUT1_EXCESS_LIMITER);
  output1.config.excessPowerRatio = config.get<uint8_t>(KEY_OUTPUT1_EXCESS_RATIO) / 100.0f;
  output1.config.weekDays = config.getString(KEY_OUTPUT1_DAYS);
  output1.temperature().setExpiration(YASOLR_MQTT_MEASUREMENT_EXPIRATION); // local or through mqtt

  // configure output 2
  output2.setSource(config.getString(KEY_OUTPUT2_SOURCE));
  output2.config.autoBypass = config.get<bool>(KEY_ENABLE_OUTPUT2_AUTO_BYPASS);
  output2.config.autoDimmer = config.get<bool>(KEY_ENABLE_OUTPUT2_AUTO_DIMMER);
  output2.config.autoStartTemperature = config.get<uint8_t>(KEY_OUTPUT2_TEMPERATURE_START);
  output2.config.autoStartTime = config.getString(KEY_OUTPUT2_TIME_START);
  output2.config.autoStopTemperature = config.get<uint8_t>(KEY_OUTPUT2_TEMPERATURE_STOP);
  output2.config.autoStopTime = config.getString(KEY_OUTPUT2_TIME_STOP);
  output2.config.bypassTimeoutSec = config.get<uint16_t>(KEY_OUTPUT2_BYPASS_TIMEOUT);
  output2.config.calibratedResistance = config.get<float>(KEY_OUTPUT2_RESISTANCE);
  output2.config.dimmerTempLimit = config.get<uint8_t>(KEY_OUTPUT2_DIMMER_TEMP_LIMITER);
  output2.config.excessPowerMin = config.get<uint16_t>(KEY_OUTPUT2_EXCESS_MIN);
  output2.config.excessPowerLimiter = config.get<uint16_t>(KEY_OUTPUT2_EXCESS_LIMITER);
  output2.config.excessPowerRatio = config.get<uint8_t>(KEY_OUTPUT2_EXCESS_RATIO) / 100.0f;
  output2.config.weekDays = config.getString(KEY_OUTPUT2_DAYS);
  output2.temperature().setExpiration(YASOLR_MQTT_MEASUREMENT_EXPIRATION); // local or through mqtt

  // Routing Tasks

  boostSchedulePersistenceMutex = xSemaphoreCreateMutex();
  esp_err_t storageResult = boostSchedulePersistenceMutex ? nvs_open("boost_schedule", NVS_READWRITE, &boostScheduleStorage) : ESP_ERR_NO_MEM;
  uint32_t first = 0;
  uint32_t second = 0;
  if (storageResult == ESP_OK) {
    storageResult = nvs_get_u32(boostScheduleStorage, "cancel_day", &first);
    if (storageResult == ESP_ERR_NVS_NOT_FOUND)
      storageResult = ESP_OK;
  }
  if (storageResult == ESP_OK) {
    storageResult = nvs_get_u32(boostScheduleStorage, "cancel2_day", &second);
    if (storageResult == ESP_ERR_NVS_NOT_FOUND)
      storageResult = ESP_OK;
  }
  uint32_t pending = 0;
  if (storageResult == ESP_OK) {
    storageResult = nvs_get_u32(boostScheduleStorage, "cancel_pending", &pending);
    if (storageResult == ESP_ERR_NVS_NOT_FOUND)
      storageResult = ESP_OK;
  }
  boostScheduleCancellations = YaSolR::BoostScheduleCancellations::fromStored(first, second, pending != 0);
  if (storageResult != ESP_OK) {
    ESP_LOGE(TAG, "Boost Heat scheduling disabled: cannot read cancellation state: %s", esp_err_to_name(storageResult));
    if (boostScheduleStorage)
      nvs_close(boostScheduleStorage);
    boostScheduleStorage = 0;
  }

  routerTask.setEnabledWhen([]() { return !router.isCalibrationRunning() || yasolr_is_boost_heat_controlling_outputs() || config.get<bool>(KEY_BOOST_SCHEDULE_ENABLE); });
  routerTask.setInterval(500);
  if (config.get<bool>(KEY_ENABLE_DEBUG))
    routerTask.enableProfiling();

  calibrationTask.setEnabledWhen([]() { return router.isCalibrationRunning(); });
  calibrationTask.setInterval(1000);
  if (config.get<bool>(KEY_ENABLE_DEBUG))
    calibrationTask.enableProfiling();

  frequencyMonitorTask.setInterval(2000);
  if (config.get<bool>(KEY_ENABLE_DEBUG))
    frequencyMonitorTask.enableProfiling();

  coreTaskManager.addTask(frequencyMonitorTask);
  coreTaskManager.addTask(routerTask);
  coreTaskManager.addTask(calibrationTask);
}
