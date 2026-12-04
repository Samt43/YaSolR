// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef YASOLR_F1ATB_ESPNOW

#include <yasolr.h>
#include <f1atb_measurements.h>
#include <driver/gpio.h>
#include <esp_now.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <algorithm>

namespace {
  constexpr uint32_t TIMEOUT_MS = 30000;
  constexpr uint8_t SENSOR_MAC[6] = {0x7c, 0xd5, 0x44, 0x35, 0x23, 0xe0};
  constexpr gpio_num_t LED_PIN = GPIO_NUM_2;
  constexpr uint32_t LED_PULSE_MS = 10;

  struct Received {
    F1ATB::Packet packet;
    uint32_t receivedAt;
  };

  QueueHandle_t queue = nullptr;
  TaskHandle_t ledTask = nullptr;
  uint32_t lastReceived = 0;
  bool hasReading = false;
  bool reportedMissing = false;
  void ledPulseTask(void*) {
    for (;;) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      esp_err_t result = gpio_set_level(LED_PIN, 1);
      if (result != ESP_OK)
        ESP_LOGE(TAG, "Failed to turn on F1ATB LED: %s", esp_err_to_name(result));
      while (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LED_PULSE_MS)) != 0) {}
      result = gpio_set_level(LED_PIN, 0);
      if (result != ESP_OK)
        ESP_LOGE(TAG, "Failed to turn off F1ATB LED: %s", esp_err_to_name(result));
    }
  }

  void initLed() {
    for (const auto& key : config.keys()) {
      if (std::strncmp(key.name, "pin_", 4) == 0 && config.get<int8_t>(key.name) == LED_PIN) {
        ESP_LOGE(TAG, "F1ATB LED disabled: GPIO 2 is assigned to %s", key.name);
        return;
      }
    }

    gpio_config_t ledConfig = {};
    ledConfig.pin_bit_mask = 1ULL << LED_PIN;
    ledConfig.mode = GPIO_MODE_OUTPUT;
    esp_err_t result = gpio_config(&ledConfig);
    if (result == ESP_OK)
      result = gpio_set_level(LED_PIN, 0);
    if (result != ESP_OK) {
      ESP_LOGE(TAG, "Failed to initialize F1ATB LED: %s", esp_err_to_name(result));
      return;
    }
    if (xTaskCreate(ledPulseTask, "F1ATB LED", 2048, nullptr, 1, &ledTask) != pdPASS) {
      ESP_LOGE(TAG, "Failed to create F1ATB LED task");
      return;
    }

    config.setValidator([](const char* key, const Mycila::config::Value& value) {
      if (std::strncmp(key, "pin_", 4) == 0 && value.as<int8_t>() == LED_PIN) {
        ESP_LOGE(TAG, "GPIO 2 is reserved for the F1ATB LED; cannot assign %s", key);
        return false;
      }
      return true;
    });
  }

  void receive(const esp_now_recv_info_t* info, const uint8_t* data, int length) {
    if (!queue || !info || !info->src_addr || std::memcmp(info->src_addr, SENSOR_MAC, sizeof(SENSOR_MAC)) != 0)
      return;
    Received reading;
    if (length < 0 || !F1ATB::decode(data, static_cast<size_t>(length), reading.packet))
      return;
    if (ledTask)
      xTaskNotifyGive(ledTask);
    reading.receivedAt = millis();
    xQueueOverwrite(queue, &reading);
  }

  Mycila::metric::Metrics metrics(const F1ATB::Packet& packet, size_t index) {
    const auto& channel = packet.channels[index];
    Mycila::metric::Metrics result;
    result.voltage = static_cast<float>(packet.voltage);
    result.current = static_cast<float>(channel.current);
    result.power = static_cast<float>(channel.power - channel.injection);
    result.apparentPower = static_cast<float>(channel.apparentPower);
    result.powerFactor = static_cast<float>(std::min(channel.powerFactor, 1.0));
    result.energy = static_cast<uint32_t>(channel.energy);
    result.energyReturned = static_cast<uint32_t>(channel.injectionEnergy);
    return result;
  }

  Mycila::Task receiverTask("F1ATB receiver", []() {
    const bool selected = grid.isUsing(Mycila::metric::Source::F1ATB_ESPNOW);
    Received reading;
    if (queue && xQueueReceive(queue, &reading, 0) == pdTRUE && selected &&
        static_cast<uint32_t>(millis() - reading.receivedAt) < TIMEOUT_MS && reading.packet.voltage > 0) {
      grid.updateMetrics(metrics(reading.packet, 0));
      f1atbSolar.updateMetrics(metrics(reading.packet, 1));
      lastReceived = reading.receivedAt;
      hasReading = true;
      reportedMissing = false;
      pidTask.requestEarlyRun();
    }

    if (!selected) {
      hasReading = false;
      reportedMissing = false;
      f1atbSolar.clearMetrics();
      return;
    }
    if (!hasReading || static_cast<uint32_t>(millis() - lastReceived) >= TIMEOUT_MS) {
      grid.clearMetrics();
      f1atbSolar.clearMetrics();
      router.noDivert();
      const bool boostHeatActive = yasolr_is_boost_heat_active();
      if (!boostHeatActive && relay1) relay1->relay().off();
      if (!boostHeatActive && relay2) relay2->relay().off();
      if (!reportedMissing) {
        if (boostHeatActive)
          ESP_LOGW(TAG, "F1ATB sensor unavailable: automatic diversion stopped; Boost Heat continues");
        else
          ESP_LOGW(TAG, "F1ATB sensor unavailable: automatic diversion and relays stopped");
        reportedMissing = true;
      }
      hasReading = false;
    }
  });
}

Mycila::metric::MetricSupport f1atbSolar;

void yasolr_init_f1atb_receiver() {
  initLed();
  queue = xQueueCreate(1, sizeof(Received));
  if (!queue)
    ESP_LOGE(TAG, "Failed to create F1ATB receiver queue");
  receiverTask.setInterval(100);
  coreTaskManager.addTask(receiverTask);
}

bool yasolr_start_f1atb_receiver() {
  if (!queue)
    return false;
  esp_err_t result = esp_now_init();
  if (result != ESP_OK) {
    ESP_LOGE(TAG, "F1ATB ESP-NOW initialization failed: %s", esp_err_to_name(result));
    return false;
  }
  result = esp_now_register_recv_cb(receive);
  if (result != ESP_OK) {
    ESP_LOGE(TAG, "F1ATB ESP-NOW callback registration failed: %s", esp_err_to_name(result));
    return false;
  }
  ESP_LOGI(TAG, "F1ATB ESP-NOW receiver started");
  return true;
}
#endif
