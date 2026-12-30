// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Copyright (C) Mathieu Carbou
 */
#include <yasolr.h>

#include <esp_partition.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>

extern const uint8_t logo_png_gz_start[] asm("_binary__pio_embed_logo_png_gz_start");
extern const uint8_t logo_png_gz_end[] asm("_binary__pio_embed_logo_png_gz_end");
extern const uint8_t logo_icon_png_gz_start[] asm("_binary__pio_embed_logo_icon_png_gz_start");
extern const uint8_t logo_icon_png_gz_end[] asm("_binary__pio_embed_logo_icon_png_gz_end");
extern const uint8_t index_html_gz_start[] asm("_binary__pio_embed_index_html_gz_start");
extern const uint8_t index_html_gz_end[] asm("_binary__pio_embed_index_html_gz_end");
extern const uint8_t config_html_gz_start[] asm("_binary__pio_embed_config_html_gz_start");
extern const uint8_t config_html_gz_end[] asm("_binary__pio_embed_config_html_gz_end");

AsyncWebServer webServer(80);
Mycila::ESPConnect espConnect(webServer);

enum class SafeBootUpdateStatus {
  IDLE,
  UPDATING,
  SUCCESS,
  FAILED
};
static SafeBootUpdateStatus safeBootUpdateStatus = SafeBootUpdateStatus::IDLE;
static std::string safeBootUpdateMessage;

using ConfigValues = std::map<const char*, Mycila::config::Value>;

static bool parseConfigBackup(const char* data, ConfigValues& settings) {
  for (const char* start = data; *start;) {
    const char* end = start + strcspn(start, "\r\n");
    std::string line(start, end - start);
    start = end;
    if (*start == '\r')
      ++start;
    if (*start == '\n')
      ++start;
    const size_t separator = line.find('=');
    if (separator == std::string::npos)
      continue;
    const auto* key = config.key(line.substr(0, separator).c_str());
    if (!key)
      continue;
    const std::string text = line.substr(separator + 1);
    if ((strcmp(key->name, KEY_BOOST_SCHEDULE_ENABLE) == 0 || strcmp(key->name, KEY_BOOST_SCHEDULE2_ENABLE) == 0) &&
        text != YASOLR_TRUE && text != YASOLR_FALSE)
      return false;
    auto value = Mycila::config::Value::fromString(text.c_str(), key->defaultValue);
    if (!value || settings.find(key->name) != settings.end())
      return false;
    settings.emplace(key->name, std::move(*value));
  }
  return true;
}

static bool scheduleValuesMatch(const ConfigValues& settings) {
  for (const auto& [key, value] : settings)
    if (yasolr_is_boost_schedule_key(key) && config.get(key) != value)
      return false;
  return true;
}

static bool collectScheduleValues(const std::map<const char*, std::string>& settings, ConfigValues& values) {
  for (const auto& [name, text] : settings) {
    if (!yasolr_is_boost_schedule_key(name))
      continue;
    const auto* key = config.key(name);
    if ((strcmp(name, KEY_BOOST_SCHEDULE_ENABLE) == 0 || strcmp(name, KEY_BOOST_SCHEDULE2_ENABLE) == 0) &&
        text != YASOLR_TRUE && text != YASOLR_FALSE)
      return false;
    auto value = Mycila::config::Value::fromString(text.c_str(), key->defaultValue);
    if (!value)
      return false;
    values.emplace(key->name, std::move(*value));
  }
  return true;
}

static void setSafeBootUpdateStatus(SafeBootUpdateStatus status, const char* msg) {
  safeBootUpdateStatus = status;
  safeBootUpdateMessage = msg;
  if (status == SafeBootUpdateStatus::FAILED) {
    ESP_LOGE(TAG, "SafeBoot Update: %s", msg);
  } else if (status == SafeBootUpdateStatus::UPDATING) {
    ESP_LOGW(TAG, "SafeBoot Update: %s", msg);
  } else {
    ESP_LOGI(TAG, "SafeBoot Update: %s", msg);
  }
}

static void collectWarnings(JsonArray warnings) {
  // mqtt
  if (config.get<bool>(KEY_ENABLE_MQTT)) {
    if (!mqtt || !mqtt->isEnabled()) {
      warnings.add("MQTT not yet started (MQTT should start 10 seconds after boot)");
    } else if (!mqtt->isConnected()) {
      warnings.add("MQTT disconnected: more information in the logs!");
    }
  }

  // pulse analyzer (ZCD)
  if (pulseAnalyzer && pulseAnalyzer->isEnabled() && !pulseAnalyzer->isOnline()) {
    warnings.add("Pulse Analyzer does not detect any Zero-Cross pulse!");
  }

  // grid source
  if (grid.isUsing(Mycila::metric::Kind::UNKNOWN) && !grid.isUsing(Mycila::metric::Source::F1ATB_ESPNOW)) {
    warnings.add("No grid source configured!");
  }
  if (grid.isUsing(Mycila::metric::Kind::MQTT)) {
    if (config.isEmpty(KEY_GRID_POWER_MQTT_TOPIC) || config.isEmpty(KEY_GRID_VOLTAGE_MQTT_TOPIC)) {
      warnings.add("MQTT topics for power/voltage not correctly set");
    }
  }

  // jsy
  for (size_t i = 0; i < 2; i++) {
    const Mycila::metric::Kind kind = i == 0 ? Mycila::metric::Kind::JSY_SERIAL1 : Mycila::metric::Kind::JSY_SERIAL2;
    if (grid.isUsing(kind) || output1.isUsing(kind) || output2.isUsing(kind)) {
      if (!jsy[i] || !jsy[i]->isEnabled()) {
        warnings.add(i == 0 ? "Unable to activate JSY (Serial1): configuration error!" : "Unable to activate JSY (Serial2): configuration error!");
      } else if (!jsy[i]->isConnected()) {
        warnings.add(i == 0 ? "JSY (Serial1) disconnected from grid!" : "JSY (Serial2) disconnected from grid!");
      }
    }
  }

  // victron
  if (grid.isUsing(Mycila::metric::Kind::VICTRON)) {
    if (!victron) {
      warnings.add("Unable to activate Victron Modbus: configuration error!");
    } else if (victron->hasError()) {
      warnings.add("Victron communication error: more information in the logs!");
    }
  }

  // fronius
  if (grid.isUsing(Mycila::metric::Kind::FRONIUS)) {
    if (!fronius) {
      warnings.add("Unable to activate Fronius Modbus: configuration error!");
    } else if (fronius->hasError()) {
      warnings.add("Fronius communication error: more information in the logs!");
    }
  }

  // pzem
  if (output1.isUsing(Mycila::metric::Kind::PZEM)) {
    if (!pzem[0] || !pzem[0]->isEnabled()) {
      warnings.add("Unable to activate Output 1 PZEM: configuration error!");
    } else if (pzem[0]->getDeviceAddress() != YASOLR_PZEM_ADDRESS_OUTPUT1) {
      warnings.add("Output 1 PZEM has incorrect device address!");
    } else if (!pzem[0]->isConnected()) {
      warnings.add("Output 1 PZEM disconnected from grid!");
    }
  }
  if (output2.isUsing(Mycila::metric::Kind::PZEM)) {
    if (!pzem[1] || !pzem[1]->isEnabled()) {
      warnings.add("Unable to activate Output 2 PZEM: configuration error!");
    } else if (pzem[1]->getDeviceAddress() != YASOLR_PZEM_ADDRESS_OUTPUT2) {
      warnings.add("Output 2 PZEM has incorrect device address!");
    } else if (!pzem[1]->isConnected()) {
      warnings.add("Output 2 PZEM disconnected from grid!");
    }
  }

  // dimmers + resistance
  if (!config.isEmpty(KEY_OUTPUT1_DIMMER)) {
    if (!output1.isDimmerEnabled()) {
      warnings.add("Unable to activate Output 1 Dimmer: configuration error!");
    } else if (!output1.isDimmerOnline()) {
      warnings.add("Output 1 Dimmer disconnected from grid!");
    } else if (!output1.config.calibratedResistance) {
      warnings.add("Output 1 Resistance not calibrated!");
    }
  }
  if (!config.isEmpty(KEY_OUTPUT2_DIMMER)) {
    if (!output2.isDimmerEnabled()) {
      warnings.add("Unable to activate Output 2 Dimmer: configuration error!");
    } else if (!output2.isDimmerOnline()) {
      warnings.add("Output 2 Dimmer disconnected from grid!");
    } else if (!output2.config.calibratedResistance) {
      warnings.add("Output 2 Resistance not calibrated!");
    }
  }

  // DS18
  if (config.get<bool>(KEY_ENABLE_SYSTEM_DS18)) {
    if (!ds18Sys || !ds18Sys->isEnabled()) {
      warnings.add("Unable to activate System DS18: configuration error!");
    } else if (ds18Sys->getLastTime() == 0) {
      warnings.add("System DS18: waiting for data...");
    } else if (ds18Sys->isExpired()) {
      warnings.add("System DS18 communication error!");
    }
  }
  if (config.get<bool>(KEY_ENABLE_OUTPUT1_DS18)) {
    if (!ds18O1 || !ds18O1->isEnabled()) {
      warnings.add("Unable to activate Output 1 DS18: configuration error!");
    } else if (ds18O1->getLastTime() == 0) {
      warnings.add("Output 1 DS18: waiting for data...");
    } else if (ds18O1->isExpired()) {
      warnings.add("Output 1 DS18 communication error!");
    }
  }
  if (config.get<bool>(KEY_ENABLE_OUTPUT2_DS18)) {
    if (!ds18O2 || !ds18O2->isEnabled()) {
      warnings.add("Unable to activate Output 2 DS18: configuration error!");
    } else if (ds18O2->getLastTime() == 0) {
      warnings.add("Output 2 DS18: waiting for data...");
    } else if (ds18O2->isExpired()) {
      warnings.add("Output 2 DS18 communication error!");
    }
  }
}

static bool startCalibration(size_t outputIndex) {
  if (router.isCalibrationRunning() || yasolr_is_boost_heat_controlling_outputs())
    return false;

  config.set<bool>(KEY_ENABLE_OUTPUT1_AUTO_BYPASS, false, false);
  config.set<bool>(KEY_ENABLE_OUTPUT1_AUTO_DIMMER, false, false);
  config.set<uint8_t>(KEY_OUTPUT1_DIMMER_LIMIT, static_cast<uint8_t>(100), false);
  config.set<bool>(KEY_ENABLE_OUTPUT2_AUTO_BYPASS, false, false);
  config.set<bool>(KEY_ENABLE_OUTPUT2_AUTO_DIMMER, false, false);
  config.set<uint8_t>(KEY_OUTPUT2_DIMMER_LIMIT, static_cast<uint8_t>(100), false);

  router.beginCalibration(outputIndex, [outputIndex]() {
    if (outputIndex == 0)
      config.set<float>(KEY_OUTPUT1_RESISTANCE, output1.config.calibratedResistance);
    else if (outputIndex == 1)
      config.set<float>(KEY_OUTPUT2_RESISTANCE, output2.config.calibratedResistance);
  });

  // because we set false to trigger events
  if (mqttPublishConfigTask)
    mqttPublishConfigTask->resume();
  if (mqttPublishTask)
    mqttPublishTask->requestEarlyRun();
  return true;
}

static bool startPZEMPairing(size_t index) {
  if (!pzemPairingTasks[index] || pzemPairingTasks[index]->running())
    return false;
  if (!pzemPairingTasks[index]->scheduled())
    pzemPairingTasks[index]->resume();
  return true;
}

void rewrites() {
  webServer.rewrite("/console/l/dark", "/logo");
  webServer.rewrite("/console/l/light", "/logo");
  webServer.rewrite("/ota/logo/dark", "/logo");
  webServer.rewrite("/ota/logo/light", "/logo");
  webServer.rewrite("/wsl/logo/dark", "/logo");
  webServer.rewrite("/wsl/logo/light", "/logo");
}

void routes() {
  // do not shadow the captive portal when it is running
  webServer
    .on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
      AsyncWebServerResponse* response = request->beginResponse(200, "text/html", index_html_gz_start, index_html_gz_end - index_html_gz_start);
      response->addHeader("Content-Encoding", "gzip");
      request->send(response);
    })
    .setFilter([](AsyncWebServerRequest* request) {
      return espConnect.getState() != Mycila::ESPConnect::State::PORTAL_STARTED;
    });

  webServer.on("/logo-icon", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse(200, "image/png", logo_icon_png_gz_start, logo_icon_png_gz_end - logo_icon_png_gz_start);
    response->addHeader("Content-Encoding", "gzip");
    response->addHeader("Cache-Control", "public, max-age=900");
    request->send(response);
  });

  webServer.on("/logo", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse(200, "image/png", logo_png_gz_start, logo_png_gz_end - logo_png_gz_start);
    response->addHeader("Content-Encoding", "gzip");
    response->addHeader("Cache-Control", "public, max-age=900");
    request->send(response);
  });

  webServer.on("/config", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncWebServerResponse* response = request->beginResponse(200, "text/html", config_html_gz_start, config_html_gz_end - config_html_gz_start);
    response->addHeader("Content-Encoding", "gzip");
    request->send(response);
  });

  webServer.on("/timezones", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse(true);
    Mycila::NTP.timezonesToJsonArray(response->getRoot().as<JsonArray>());
    response->setLength();
    request->send(response);
  });
}

void rest_api() {
  ESP_LOGI(TAG, "Initialize REST API");

  // debug

  // simulate a crash
  webServer.on("/api/debug/crash", HTTP_GET, [](AsyncWebServerRequest* request) {
    volatile int* p = nullptr;
    *p = 42;
  });

  webServer.on("/api/debug", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    JsonObject root = response->getRoot();
    const float voltage = grid.getVoltage().value_or(NAN);

    Mycila::AppInfo.toJson(root["app"].to<JsonObject>());

    config.toJson(root["config"].to<JsonObject>());

    grid.toJson(root["grid"].to<JsonObject>());
#ifdef YASOLR_F1ATB_ESPNOW
    Mycila::metric::Metrics solarMetrics;
    if (f1atbSolar.readMetrics(solarMetrics))
      Mycila::metric::Metrics::toJson(root["f1atb"]["solar"].to<JsonObject>(), solarMetrics);
#endif

    if (jsy[0])
      jsy[0]->toJson(root["jsy"]["serial1"].to<JsonObject>());
    if (jsy[1])
      jsy[1]->toJson(root["jsy"]["serial2"].to<JsonObject>());

    espConnect.toJson(root["network"].to<JsonObject>());

    pidController.toJson(root["pid"].to<JsonObject>());

    if (pulseAnalyzer)
      pulseAnalyzer->toJson(root["pulse_analyzer"].to<JsonObject>());

    // relays
    if (relay1)
      relay1->toJson(root["relay1"].to<JsonObject>());
    if (relay2)
      relay2->toJson(root["relay2"].to<JsonObject>());

    // router
    router.toJson(root["router"].to<JsonObject>(), voltage);

    // output 1
    output1.toJson(root["router"]["output1"].to<JsonObject>(), voltage);
    if (ds18O1)
      ds18O1->toJson(root["router"]["output1"]["ds18"].to<JsonObject>());
    if (pzem[0])
      pzem[0]->toJson(root["router"]["output1"]["pzem"].to<JsonObject>());

    // output 2
    output2.toJson(root["router"]["output2"].to<JsonObject>(), voltage);
    if (ds18O2)
      ds18O2->toJson(root["router"]["output2"]["ds18"].to<JsonObject>());
    if (pzem[1])
      pzem[1]->toJson(root["router"]["output2"]["pzem"].to<JsonObject>());

    // system
    Mycila::System::toJson(root["system"].to<JsonObject>());
    if (ds18Sys)
      ds18Sys->toJson(root["system"]["ds18"].to<JsonObject>());
    lights.toJson(root["system"]["leds"].to<JsonObject>());

    // remote_jsy
    if (jsyRemoteTask)
      root["system"]["remote_jsy"]["msg_rate"] = yasolr_jsy_remote_message_rate();

    // shelly_lnm
    if (shellyLnmTask)
      root["system"]["shelly_lnm"]["msg_rate"] = yasolr_shelly_lnm_message_rate();

    // stack
    Mycila::TaskMonitor.toJson(root["system"]["stack"].to<JsonObject>());

    // tasks
    JsonObject tasks = root["system"]["task"].to<JsonObject>();
    coreTaskManager.toJson(tasks[coreTaskManager.name()].to<JsonObject>());
    if (jsyTaskManager)
      jsyTaskManager->toJson(tasks[jsyTaskManager->name()].to<JsonObject>());
    unsafeTaskManager.toJson(tasks[unsafeTaskManager.name()].to<JsonObject>());

    if (victron)
      victron->toJson(root["victron"].to<JsonObject>());

    if (fronius)
      fronius->toJson(root["fronius"].to<JsonObject>());

    // libs versions
    JsonObject library = root["system"]["lib"].to<JsonObject>();
    library["ArduinoJson"] = ARDUINOJSON_VERSION;
    library["AsyncTCP"] = ASYNCTCP_VERSION;
    library["CRC"] = CRC_LIB_VERSION;
    library["ESPAsyncWebServer"] = ASYNCWEBSERVER_VERSION;
    library["MycilaConfig"] = MYCILA_CONFIG_VERSION;
    library["MycilaDimmer"] = MYCILA_DIMMER_VERSION;
    library["MycilaDS18"] = MYCILA_DS18_VERSION;
    library["MycilaEasyDisplay"] = MYCILA_EASY_DISPLAY_VERSION;
    library["MycilaESPConnect"] = ESPCONNECT_VERSION;
    library["MycilaHADiscovery"] = MYCILA_HA_VERSION;
    library["MycilaJSY"] = MYCILA_JSY_VERSION;
    library["MycilaMQTT"] = MYCILA_MQTT_VERSION;
    library["MycilaNTP"] = MYCILA_NTP_VERSION;
    library["MycilaPulseAnalyzer"] = MYCILA_PULSE_VERSION;
    library["MycilaPZEM"] = MYCILA_PZEM_VERSION;
    library["MycilaRelay"] = MYCILA_RELAY_VERSION;
    library["MycilaSystem"] = MYCILA_SYSTEM_VERSION;
    library["MycilaTaskManager"] = MYCILA_TASK_MANAGER_VERSION;
    library["MycilaTaskMonitor"] = MYCILA_TASK_MONITOR_VERSION;
    library["MycilaTrafficLight"] = MYCILA_TRAFFIC_LIGHT_VERSION;
    library["MycilaUtilities"] = MYCILA_UTILITIES_VERSION;

    response->setLength();
    request->send(response);
  });

  webServer.on("/api/diagnostics", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    JsonObject root = response->getRoot();
    pidController.toJson(root["pid"].to<JsonObject>());
    Mycila::System::toJson(root["system"].to<JsonObject>());
    Mycila::TaskMonitor.toJson(root["system"]["stack"].to<JsonObject>());
    JsonObject tasks = root["system"]["task"].to<JsonObject>();
    coreTaskManager.toJson(tasks[coreTaskManager.name()].to<JsonObject>());
    if (jsyTaskManager)
      jsyTaskManager->toJson(tasks[jsyTaskManager->name()].to<JsonObject>());
    unsafeTaskManager.toJson(tasks[unsafeTaskManager.name()].to<JsonObject>());
    grid.toJson(root["grid"].to<JsonObject>());
    if (pulseAnalyzer)
      pulseAnalyzer->toJson(root["pulse_analyzer"].to<JsonObject>());
    if (relay1)
      relay1->toJson(root["relay1"].to<JsonObject>());
    if (relay2)
      relay2->toJson(root["relay2"].to<JsonObject>());
    const float voltage = grid.getVoltage().value_or(NAN);
    output1.toJson(root["outputs"]["output1"].to<JsonObject>(), voltage);
    output2.toJson(root["outputs"]["output2"].to<JsonObject>(), voltage);
    if (ds18Sys)
      ds18Sys->toJson(root["system"]["ds18"].to<JsonObject>());
    if (ds18O1)
      ds18O1->toJson(root["outputs"]["output1"]["ds18"].to<JsonObject>());
    if (ds18O2)
      ds18O2->toJson(root["outputs"]["output2"]["ds18"].to<JsonObject>());
    if (pzem[0])
      pzem[0]->toJson(root["outputs"]["output1"]["pzem"].to<JsonObject>());
    if (pzem[1])
      pzem[1]->toJson(root["outputs"]["output2"]["pzem"].to<JsonObject>());
    if (jsy[0])
      jsy[0]->toJson(root["jsy"]["serial1"].to<JsonObject>());
    if (jsy[1])
      jsy[1]->toJson(root["jsy"]["serial2"].to<JsonObject>());
    JsonObject pins = root["pins"].to<JsonObject>();
    for (const auto& key : config.keys()) {
      if (std::strncmp(key.name, "pin_", 4) != 0)
        continue;
      const int pin = config.get<int8_t>(key.name);
      JsonObject entry = pins[key.name].to<JsonObject>();
      entry["pin"] = pin;
      entry["valid_input"] = pin >= 0 && pin < 64 && GPIO_IS_VALID_GPIO(pin);
      entry["valid_output"] = pin >= 0 && pin < 64 && GPIO_IS_VALID_OUTPUT_GPIO(pin);
    }
#ifdef YASOLR_F1ATB_ESPNOW
    root["reserved_f1atb_led"] = 2;
#endif
    response->setLength();
    request->send(response);
  });

  // config

  webServer.on("/api/config/backup", HTTP_GET, [](AsyncWebServerRequest* request) {
    StreamString body;
    body.reserve(4096);
    config.backup(body);
    AsyncWebServerResponse* response = request->beginResponse(200, "text/plain", body);
    const time_t now = Mycila::Time::getUnixTime(); // returns 0 if time not available (NTP not synced)
    if (now) {
      struct tm timeInfo;
      localtime_r(&now, &timeInfo);
      // 49 chars + '\0' = 50: attachment; filename="config-YYYYMMDDHHMMSS.txt"
      char header[64];
      strftime(header, sizeof(header), "attachment; filename=\"config-%Y%m%d%H%M%S.txt\"", &timeInfo);
      response->addHeader("Content-Disposition", header);
    } else {
      response->addHeader("Content-Disposition", "attachment; filename=\"config.txt\"");
    }
    request->send(response);
  });

  webServer
    .on(
      "/api/config/restore",
      HTTP_POST,
      [](AsyncWebServerRequest* request) {
        if (!request->_tempObject) {
          request->send(400, "text/plain", "No config file uploaded");
        } else {
          StreamString* buffer = reinterpret_cast<StreamString*>(request->_tempObject);
          ConfigValues settings;
          const bool parsed = parseConfigBackup((*buffer).c_str(), settings);
          delete buffer;
          request->_tempObject = nullptr;
          if (!parsed) {
            request->send(400, "text/plain", "Invalid configuration backup");
            return;
          }
          if (!yasolr_lock_boost_schedule_config()) {
            request->send(503, "text/plain", "Boost Heat schedule configuration unavailable");
            return;
          }
          if (!yasolr_validate_boost_schedule_updates(settings)) {
            yasolr_unlock_boost_schedule_config();
            request->send(400, "text/plain", "Restore would create an invalid or overlapping Boost Heat schedule; adjust the schedule first");
            return;
          }
          config.restore(settings);
          const bool saved = scheduleValuesMatch(settings);
          yasolr_unlock_boost_schedule_config();
          if (!saved) {
            ESP_LOGE(TAG, "Configuration restore did not save all Boost Heat schedule settings");
            request->send(500, "text/plain", "Configuration restore was incomplete");
          } else {
            request->send(200, "text/plain", "OK");
          }
        }
      },
      [](AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
        if (!index) {
          if (request->_tempObject) {
            delete reinterpret_cast<StreamString*>(request->_tempObject);
          }
          StreamString* buffer = new StreamString();
          buffer->reserve(4096);
          request->_tempObject = buffer;
        }
        if (len) {
          reinterpret_cast<StreamString*>(request->_tempObject)->write(data, len);
        }
      });

  webServer
    .on(
      "/api/safeboot/upload",
      HTTP_POST,
      [](AsyncWebServerRequest* request) {
        if (request->_tempObject) {
          request->_tempObject = nullptr;
          setSafeBootUpdateStatus(SafeBootUpdateStatus::SUCCESS, "Update complete!");
          request->send(200);
        } else {
          request->send(400, "text/plain", safeBootUpdateMessage.c_str());
        }
      },
      [](AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
        if (!index) {
          const esp_partition_t* partition = esp_partition_find_first(esp_partition_type_t::ESP_PARTITION_TYPE_APP, esp_partition_subtype_t::ESP_PARTITION_SUBTYPE_APP_FACTORY, YASOLR_SAFEBOOT_PARTITION_NAME);
          if (partition) {
            ESP_LOGW(TAG, "Updating Safeboot recovery partition");
            setSafeBootUpdateStatus(SafeBootUpdateStatus::UPDATING, "Updating...");
            if (esp_partition_erase_range(partition, 0, partition->size) == ESP_OK) {
              ESP_LOGI(TAG, "Safeboot partition formatted");
              request->_tempObject = const_cast<void*>(reinterpret_cast<const void*>(partition));
            } else {
              setSafeBootUpdateStatus(SafeBootUpdateStatus::FAILED, "Failed to format partition. Update aborted.");
            }
          } else {
            setSafeBootUpdateStatus(SafeBootUpdateStatus::FAILED, "partition not found!");
          }
        }
        if (len && request->_tempObject) {
          const esp_partition_t* partition = reinterpret_cast<const esp_partition_t*>(request->_tempObject);
          if (esp_partition_write_raw(partition, index, data, len) != ESP_OK) {
            setSafeBootUpdateStatus(SafeBootUpdateStatus::FAILED, "Failed writing recovery partition!");
            request->_tempObject = nullptr;
          }
        }
      });

  webServer
    .on(
      "/api/config/mqttServerCertificate",
      HTTP_POST,
      [](AsyncWebServerRequest* request) {
        AsyncWebServerResponse* response = request->beginResponse(200, "text/plain", "OK");
        if (!LittleFS.exists(YASOLR_MQTT_SERVER_CERT_FILE)) {
          request->send(400, "text/plain", "No PEM server certificate file uploaded");
        } else {
          File serverCertFile = LittleFS.open(YASOLR_MQTT_SERVER_CERT_FILE, "r");
          ESP_LOGI(TAG, "Uploaded MQTT PEM server certificate:\n%s", serverCertFile.readString().c_str());
          serverCertFile.close();
          request->send(response);
        }
      },
      [](AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
        if (!index)
          request->_tempFile = LittleFS.open(YASOLR_MQTT_SERVER_CERT_FILE, "w");
        if (len)
          request->_tempFile.write(data, len);
        if (final)
          request->_tempFile.close();
      });

  webServer.on("/api/config", HTTP_POST, [](AsyncWebServerRequest* request) {
    std::map<const char*, std::string> settings;
    for (size_t i = 0, max = request->params(); i < max; i++) {
      const AsyncWebParameter* p = request->getParam(i);
      if (p->isPost() && !p->isFile()) {
        const char* keyRef = config.keyRef(p->name().c_str());
        if (keyRef)
          settings[keyRef] = p->value().c_str();
      }
    }
    ConfigValues schedule;
    if (!collectScheduleValues(settings, schedule)) {
      request->send(400, "text/plain", "Invalid Boost Heat schedule setting");
      return;
    }
    if (!yasolr_lock_boost_schedule_config()) {
      request->send(503, "text/plain", "Boost Heat schedule configuration unavailable");
      return;
    }
    if (!yasolr_validate_boost_schedule_updates(schedule)) {
      yasolr_unlock_boost_schedule_config();
      request->send(400, "text/plain", "Invalid or overlapping Boost Heat schedule");
      return;
    }
    if (!settings.empty())
      config.set(settings);
    const bool saved = scheduleValuesMatch(schedule);
    yasolr_unlock_boost_schedule_config();
    if (!saved) {
      ESP_LOGE(TAG, "Failed to save Boost Heat schedule settings");
      request->send(500, "text/plain", "Failed to save Boost Heat schedule");
    } else {
      request->send(200);
    }
  });

  webServer.on("/api/grid-sources", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send(200, "text/plain", YASOLR_SOURCES_GRID);
  });

  webServer.on("/api/config", HTTP_GET, [](AsyncWebServerRequest* request) {
    const size_t pcount = request->params();
    if (pcount) {
      std::map<const char*, std::string> settings;
      std::vector<const char*> resets;
      for (size_t i = 0; i < pcount; i++) {
        const AsyncWebParameter* p = request->getParam(i);
        const char* keyRef = config.keyRef(p->name().c_str());
        if (keyRef) {
          if (p->value().isEmpty()) {
            if (yasolr_is_boost_schedule_key(keyRef))
              settings[keyRef] = config.key(keyRef)->defaultValue.toString();
            else
              resets.push_back(keyRef);
          } else {
            settings[keyRef] = p->value().c_str();
          }
        }
      }
      ConfigValues schedule;
      if (!collectScheduleValues(settings, schedule)) {
        request->send(400, "text/plain", "Invalid Boost Heat schedule setting");
        return;
      }
      if (!yasolr_lock_boost_schedule_config()) {
        request->send(503, "text/plain", "Boost Heat schedule configuration unavailable");
        return;
      }
      if (!yasolr_validate_boost_schedule_updates(schedule)) {
        yasolr_unlock_boost_schedule_config();
        request->send(400, "text/plain", "Invalid or overlapping Boost Heat schedule");
        return;
      }
      for (const char* key : resets)
        config.unset(key);
      if (!settings.empty())
        config.set(settings);
      const bool saved = scheduleValuesMatch(schedule);
      yasolr_unlock_boost_schedule_config();
      if (!saved) {
        ESP_LOGE(TAG, "Failed to save Boost Heat schedule settings");
        request->send(500, "text/plain", "Failed to save Boost Heat schedule");
        return;
      }
    }

    AsyncJsonResponse* response = new AsyncJsonResponse(false);
    config.toJson(response->getRoot());
    response->setLength();
    request->send(response);
  });

  // system

  webServer.on("/api/system/restart", HTTP_GET | HTTP_POST, [](AsyncWebServerRequest* request) {
    restartTask.resume();
    request->send(200);
  });

  webServer.on("/api/system/safeboot", HTTP_GET | HTTP_POST, [](AsyncWebServerRequest* request) {
    safeBootTask.resume();
    request->send(200);
  });

  webServer.on("/api/system/reset", HTTP_GET | HTTP_POST, [](AsyncWebServerRequest* request) {
    resetTask.resume();
    request->send(200);
  });

  static const auto collectSystem = [](JsonObject root) {
    root["app"]["manufacturer"] = Mycila::AppInfo.manufacturer;
    root["app"]["model"] = Mycila::AppInfo.model;
    root["app"]["name"] = Mycila::AppInfo.name;
    root["app"]["version"] = Mycila::AppInfo.version;
    root["app"]["latest_version"] = Mycila::AppInfo.latestVersion;

    root["device"]["boots"] = Mycila::System::getBootCount();
    root["device"]["cores"] = ESP.getChipCores();
    root["device"]["cpu_freq"] = ESP.getCpuFreqMHz();

    Mycila::System::Memory memory;
    Mycila::System::getMemory(memory);
    root["device"]["heap"]["total"] = memory.total;
    root["device"]["heap"]["usage"] = memory.usage;
    root["device"]["heap"]["used"] = memory.used;

    root["device"]["id"] = Mycila::AppInfo.id;
    root["device"]["model"] = ESP.getChipModel();
    root["device"]["revision"] = ESP.getChipRevision();
    root["device"]["uptime"] = Mycila::System::getUptime();

    root["firmware"]["build"]["branch"] = Mycila::AppInfo.buildBranch;
    root["firmware"]["build"]["env"] = Mycila::AppInfo.buildEnv;
    root["firmware"]["build"]["hash"] = Mycila::AppInfo.buildHash;
    root["firmware"]["build"]["timestamp"] = Mycila::AppInfo.buildDate;
    root["firmware"]["debug"] = Mycila::AppInfo.debug;

    root["network"]["eth"]["ip_address"] = espConnect.getIPAddress(Mycila::ESPConnect::Mode::ETH).toString();
    root["network"]["eth"]["mac_address"] = espConnect.getMACAddress(Mycila::ESPConnect::Mode::ETH);

    root["network"]["hostname"] = espConnect.getConfig().hostname;
    root["network"]["ip_address"] = espConnect.getIPAddress().toString();
    root["network"]["mac_address"] = espConnect.getMACAddress();
    switch (espConnect.getMode()) {
      case Mycila::ESPConnect::Mode::ETH:
        root["network"]["mode"] = "eth";
        break;
      case Mycila::ESPConnect::Mode::STA:
        root["network"]["mode"] = "wifi";
        break;
      case Mycila::ESPConnect::Mode::AP:
        root["network"]["mode"] = "ap";
        break;
      default:
        root["network"]["mode"] = "";
        break;
    }

    root["network"]["ntp"] = YASOLR_STATE(Mycila::NTP.isSynced());

    root["network"]["wifi"]["bssid"] = espConnect.getWiFiBSSID();
    root["network"]["wifi"]["ip_address"] = espConnect.getIPAddress(Mycila::ESPConnect::Mode::STA).toString();
    root["network"]["wifi"]["mac_address"] = espConnect.getMACAddress(Mycila::ESPConnect::Mode::STA);
    root["network"]["wifi"]["quality"] = espConnect.getWiFiSignalQuality();
    root["network"]["wifi"]["rssi"] = espConnect.getWiFiRSSI();
    root["network"]["wifi"]["ssid"] = espConnect.getWiFiSSID();

    if (jsyRemoteTask)
      root["remote_jsy"]["msg_rate"] = yasolr_jsy_remote_message_rate();

    if (shellyLnmTask)
      root["shelly_lnm"]["msg_rate"] = yasolr_shelly_lnm_message_rate();
  };

  webServer.on("/api/system", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    collectSystem(response->getRoot());
    response->setLength();
    request->send(response);
  });

  // grid

  static const auto collectTime = [](JsonObject root) {
    const time_t now = Mycila::Time::getUnixTime();
    if (now) {
      struct tm timeInfo;
      localtime_r(&now, &timeInfo);
      char localTime[9];
      strftime(localTime, sizeof(localTime), "%H:%M:%S", &timeInfo);
      root["local"] = localTime;
    } else {
      root["local"] = nullptr;
    }
  };

  webServer.on("/api/time", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    collectTime(response->getRoot());
    response->setLength();
    request->send(response);
  });

  webServer.on("/api/time", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (!request->hasParam("timestamp", true)) {
      request->send(400, "text/plain", "Missing timestamp");
      return;
    }
    const String value = request->getParam("timestamp", true)->value();
    if (value.isEmpty()) {
      request->send(400, "text/plain", "Invalid timestamp");
      return;
    }
    for (size_t i = 0; i < value.length(); i++) {
      if (value[i] < '0' || value[i] > '9') {
        request->send(400, "text/plain", "Invalid timestamp");
        return;
      }
    }
    errno = 0;
    char* end = nullptr;
    const unsigned long long seconds = std::strtoull(value.c_str(), &end, 10);
    if (errno == ERANGE || *end != '\0' || seconds < 946684800ULL || seconds > 4102444800ULL) {
      request->send(400, "text/plain", "Timestamp out of range");
      return;
    }
    timeval tv = {};
    tv.tv_sec = static_cast<time_t>(seconds);
    if (!Mycila::NTP.sync(tv)) {
      request->send(500, "text/plain", "Unable to synchronize time");
      return;
    }
    request->send(200);
  });

  static const auto collectGrid = [](JsonObject root) {
    Mycila::metric::Metrics metrics;
    grid.readMetrics(metrics);
    Mycila::metric::Metrics::toJson(root, metrics);
    const float zeroCrossFrequency = yasolr_zero_cross_frequency();
    if (zeroCrossFrequency > 0)
      root["zero_cross_frequency"] = zeroCrossFrequency;
    else
      root["zero_cross_frequency"] = nullptr;
  };

  webServer.on("/api/grid", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    collectGrid(response->getRoot());
    response->setLength();
    request->send(response);
  });

  static const auto collectSolar = [](JsonObject root) {
#ifdef YASOLR_F1ATB_ESPNOW
    Mycila::metric::Metrics metrics;
    if (f1atbSolar.readMetrics(metrics))
      Mycila::metric::Metrics::toJson(root, metrics);
#endif
  };

  webServer.on("/api/f1atb/solar", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    collectSolar(response->getRoot());
    response->setLength();
    request->send(response);
  });

  // router relays
 
  webServer.on("/api/router/relay1", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (yasolr_is_boost_heat_controlling_outputs()) {
      request->send(409);
      return;
    }
    if (relay1 && relay1->isEnabled() && request->hasParam("state", true)) {
      std::string state = request->getParam("state", true)->value().c_str();
      if (state == YASOLR_ON) {
        relay1->trySwitchRelay(true);
      } else if (state == YASOLR_OFF) {
        relay1->trySwitchRelay(false);
      }
    }
    request->send(200);
  });

  webServer.on("/api/router/relay2", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (yasolr_is_boost_heat_controlling_outputs()) {
      request->send(409);
      return;
    }
    if (relay2 && relay2->isEnabled() && request->hasParam("state", true)) {
      std::string state = request->getParam("state", true)->value().c_str();
      if (state == YASOLR_ON) {
        relay2->trySwitchRelay(true);
      } else if (state == YASOLR_OFF) {
        relay2->trySwitchRelay(false);
      }
    }
    request->send(200);
  });

  // router dimmers

  webServer.on("/api/router/output1/dimmer", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (yasolr_is_boost_heat_controlling_outputs()) {
      request->send(409);
      return;
    }
    if (request->hasParam("duty_cycle", true)) {
      output1.setDimmerDutyCycle(request->getParam("duty_cycle", true)->value().toFloat() / 100.0f);
      request->send(200);
    } else {
      request->send(400);
    }
  });

  webServer.on("/api/router/output2/dimmer", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (yasolr_is_boost_heat_controlling_outputs()) {
      request->send(409);
      return;
    }
    if (request->hasParam("duty_cycle", true)) {
      output2.setDimmerDutyCycle(request->getParam("duty_cycle", true)->value().toFloat() / 100.0f);
      request->send(200);
    } else {
      request->send(400);
    }
  });

  // router bypass

  webServer.on("/api/router/output1/bypass", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (yasolr_is_boost_heat_controlling_outputs()) {
      request->send(409);
      return;
    }
    if (request->hasParam("state", true)) {
      std::string state = request->getParam("state", true)->value().c_str();
      if (state == YASOLR_ON) {
        output1.setBypassOn();
      } else if (state == YASOLR_OFF) {
        output1.setBypassOff();
      }
      request->send(200);
    } else {
      request->send(400);
    }
  });

  webServer.on("/api/router/output2/bypass", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (yasolr_is_boost_heat_controlling_outputs()) {
      request->send(409);
      return;
    }
    if (request->hasParam("state", true)) {
      std::string state = request->getParam("state", true)->value().c_str();
      if (state == YASOLR_ON) {
        output2.setBypassOn();
      } else if (state == YASOLR_OFF) {
        output2.setBypassOff();
      }
      request->send(200);
    } else {
      request->send(400);
    }
  });

  webServer.on("/api/router/boost-heat/schedule", HTTP_POST, [](AsyncWebServerRequest* request) {
    const bool hasEnabled = request->hasParam("enabled", true);
    const bool hasStart = request->hasParam("start", true);
    const bool hasEnd = request->hasParam("end", true);
    const bool hasEnabled2 = request->hasParam("enabled2", true);
    const bool hasStart2 = request->hasParam("start2", true);
    const bool hasEnd2 = request->hasParam("end2", true);
    if (static_cast<int>(hasEnabled) + static_cast<int>(hasStart) + static_cast<int>(hasEnd) +
        static_cast<int>(hasEnabled2) + static_cast<int>(hasStart2) + static_cast<int>(hasEnd2) != 1) {
      request->send(400, "text/plain", "Specify exactly one schedule setting");
      return;
    }

    Mycila::config::Result result = Mycila::config::Status::ERR_INVALID_VALUE;
    if (!yasolr_lock_boost_schedule_config()) {
      request->send(503, "text/plain", "Boost Heat schedule configuration unavailable");
      return;
    }
    if (hasEnabled || hasEnabled2) {
      const String value = request->getParam(hasEnabled ? "enabled" : "enabled2", true)->value();
      if (value != YASOLR_TRUE && value != YASOLR_FALSE) {
        yasolr_unlock_boost_schedule_config();
        request->send(400, "text/plain", "enabled must be true or false");
        return;
      }
      result = config.set<bool>(hasEnabled ? KEY_BOOST_SCHEDULE_ENABLE : KEY_BOOST_SCHEDULE2_ENABLE, value == YASOLR_TRUE);
    } else {
      const char* key = hasStart ? KEY_BOOST_SCHEDULE_START : hasEnd ? KEY_BOOST_SCHEDULE_END :
                        hasStart2 ? KEY_BOOST_SCHEDULE2_START : KEY_BOOST_SCHEDULE2_END;
      const char* field = hasStart ? "start" : hasEnd ? "end" : hasStart2 ? "start2" : "end2";
      result = config.setString(key, request->getParam(field, true)->value().c_str());
    }
    yasolr_unlock_boost_schedule_config();

    if (result)
      request->send(200);
    else if (result == Mycila::config::Status::ERR_INVALID_VALUE)
      request->send(400, "text/plain", "Invalid schedule: use distinct HH:MM times and non-overlapping windows");
    else
      request->send(500, "text/plain", "Failed to save Boost Heat schedule");
  });

  webServer.on("/api/router/boost-heat", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (!request->hasParam("state", true)) {
      request->send(400);
      return;
    }

    const std::string state = request->getParam("state", true)->value().c_str();
    if (state == YASOLR_ON) {
      if (yasolr_start_boost_heat())
        request->send(200);
      else
        request->send(409, "text/plain", "Boost Heat unavailable");
    } else if (state == YASOLR_OFF) {
      yasolr_stop_boost_heat();
      request->send(200);
    } else {
      request->send(400);
    }
  });

  static const auto collectRouter = [](JsonObject root) {
    root["lights"] = lights.toString();
    root["boost_heat"]["active"] = yasolr_is_boost_heat_active();
    root["boost_heat"]["remaining_seconds"] = yasolr_boost_heat_remaining_seconds();
    root["boost_heat"]["duration_hours"] = config.get<uint8_t>(KEY_BOOST_HEAT_DURATION);
    if (!yasolr_lock_boost_schedule_config())
      return false;
    root["boost_heat"]["schedule_enabled"] = config.get<bool>(KEY_BOOST_SCHEDULE_ENABLE);
    root["boost_heat"]["schedule_start"] = config.getString(KEY_BOOST_SCHEDULE_START);
    root["boost_heat"]["schedule_end"] = config.getString(KEY_BOOST_SCHEDULE_END);
    root["boost_heat"]["schedule2_enabled"] = config.get<bool>(KEY_BOOST_SCHEDULE2_ENABLE);
    root["boost_heat"]["schedule2_start"] = config.getString(KEY_BOOST_SCHEDULE2_START);
    root["boost_heat"]["schedule2_end"] = config.getString(KEY_BOOST_SCHEDULE2_END);
    yasolr_unlock_boost_schedule_config();
    if (relay1) {
      root["relay1"] = YASOLR_STATE(relay1->isOn());
      root["relay1_auto"] = relay1->isAutoRelayEnabled();
    }
    if (relay2) {
      root["relay2"] = YASOLR_STATE(relay2->isOn());
      root["relay2_auto"] = relay2->isAutoRelayEnabled();
    }
    if (ds18Sys) {
      std::optional<float> temperature = ds18Sys->getTemperature();
      if (temperature.has_value())
        root["temperature"] = temperature.value();
    }

    std::optional<float> gridVoltage = grid.getVoltage();
    std::optional<float> gridPower = grid.getPower();

    Mycila::metric::Metrics routerMetrics;
    router.getRoutedMetrics(routerMetrics, gridVoltage.value_or(NAN));

    if (gridPower.has_value())
      root["virtual_grid_power"] = gridPower.value() - routerMetrics.power;

    Mycila::metric::Metrics::toJson(root["metrics"].to<JsonObject>(), routerMetrics);

    for (const auto& output : router.getOutputs()) {
      JsonObject json = root[output->getMqttName()].to<JsonObject>();
      json["state"] = output->getStateName();
      json["bypass"] = YASOLR_STATE(output->isBypassOn());
      json["manual_bypass"] = output->isManualBypassEnabled();
      json["auto_bypass"] = output->isAutoBypassEnabled();
      json["auto_dimmer"] = output->config.autoDimmer;
      json["bypass_available"] = output->isBypassRelayEnabled() || output->isDimmerOnline();
      json["dimmer_available"] = output->isDimmerOnline();
      json["dimmer"] = YASOLR_STATE(output->isDimmerOn());
      json["consuming"] = output->getConsumingStateName();
      json["duty_cycle"] = output->getDimmerDutyCycle() * 100.0f;
      if (output->temperature().isPresent()) {
        json["temperature"] = output->temperature().get();
      }

      Mycila::metric::Metrics outputMetrics;
      output->getRoutedMetrics(outputMetrics, gridVoltage.value_or(NAN));
      Mycila::metric::Metrics::toJson(json["metrics"].to<JsonObject>(), outputMetrics);
      float harmonics[11];
      if (output->computeHarmonics(harmonics, 11)) {
        JsonArray values = json["harmonics"].to<JsonArray>();
        for (float harmonic : harmonics)
          values.add(std::isfinite(harmonic) ? harmonic : NAN);
      }
    }
    return true;
  };

  webServer.on("/api/router", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    if (!collectRouter(response->getRoot())) {
      delete response;
      request->send(503, "text/plain", "Boost Heat schedule configuration unavailable");
      return;
    }
    response->setLength();
    request->send(response);
  });

  webServer.on("/api/warnings", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse(true);
    collectWarnings(response->getRoot().as<JsonArray>());
    response->setLength();
    request->send(response);
  });

  static AsyncWebSocket live("/api/live");
  live.handleHandshake([](AsyncWebServerRequest* request) {
    const String& origin = request->header("Origin");
    return origin.isEmpty() || origin == "http://" + request->host() || origin == "https://" + request->host();
  });
  webServer.addHandler(&live);

  static Mycila::Task liveTask("Dashboard", []() {
    live.cleanupClients();
    if (!live.count() || !live.availableForWriteAll())
      return;

    JsonDocument doc;
    if (!collectRouter(doc["router"].to<JsonObject>())) {
      ESP_LOGW(TAG, "Dashboard: Boost Heat schedule configuration unavailable");
      return;
    }
    collectGrid(doc["grid"].to<JsonObject>());
    collectSolar(doc["solar"].to<JsonObject>());
    collectTime(doc["time"].to<JsonObject>());
    collectSystem(doc["system"].to<JsonObject>());
    collectWarnings(doc["warnings"].to<JsonArray>());
    if (doc.overflowed()) {
      ESP_LOGE(TAG, "Dashboard snapshot exceeds available memory");
      return;
    }

    auto buffer = live.makeBuffer(measureJson(doc));
    if (!buffer || !buffer->get() || serializeJson(doc, buffer->get(), buffer->length()) != buffer->length()) {
      delete buffer;
      ESP_LOGE(TAG, "Cannot serialize dashboard snapshot");
      return;
    }
    live.textAll(buffer);
  });
  liveTask.setInterval(1000);
  unsafeTaskManager.addTask(liveTask);

  webServer.on("/api/router/output1/calibrate", HTTP_POST, [](AsyncWebServerRequest* request) {
    request->send(startCalibration(0) ? 200 : 409);
  });

  webServer.on("/api/router/output2/calibrate", HTTP_POST, [](AsyncWebServerRequest* request) {
    request->send(startCalibration(1) ? 200 : 409);
  });

  webServer.on("/api/router/output1/pzem-sync", HTTP_POST, [](AsyncWebServerRequest* request) {
    request->send(startPZEMPairing(0) ? 200 : 409);
  });

  webServer.on("/api/router/output2/pzem-sync", HTTP_POST, [](AsyncWebServerRequest* request) {
    request->send(startPZEMPairing(1) ? 200 : 409);
  });

  webServer.on("/api/system/energy-reset", HTTP_POST, [](AsyncWebServerRequest* request) {
    if (jsy[0])
      jsy[0]->resetEnergy();
    if (jsy[1])
      jsy[1]->resetEnergy();
    if (pzem[0])
      pzem[0]->resetEnergy();
    if (pzem[1])
      pzem[1]->resetEnergy();
    request->send(200);
  });

  webServer.on("/api/config/mqttServerCertificate", HTTP_DELETE, [](AsyncWebServerRequest* request) {
    if (LittleFS.exists(YASOLR_MQTT_SERVER_CERT_FILE) && LittleFS.remove(YASOLR_MQTT_SERVER_CERT_FILE)) {
      ESP_LOGW(TAG, "MQTT server certificate deleted successfully!");
      request->send(200);
    } else {
      request->send(404);
    }
  });

  webServer.on("/api/safeboot/status", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    JsonObject root = response->getRoot();
    root["state"] = safeBootUpdateStatus == SafeBootUpdateStatus::UPDATING ? "updating" : safeBootUpdateStatus == SafeBootUpdateStatus::SUCCESS ? "success"
                                                                                       : safeBootUpdateStatus == SafeBootUpdateStatus::FAILED  ? "failed"
                                                                                                                                               : "idle";
    root["message"] = safeBootUpdateMessage;
    response->setLength();
    request->send(response);
  });

  webServer.on("/api" YASOLR_LOG_FILE, HTTP_GET, [](AsyncWebServerRequest* request) {
    if (LittleFS.exists(YASOLR_LOG_FILE)) {
      LittleFS.open(YASOLR_LOG_FILE, "r");
      request->send(LittleFS, YASOLR_LOG_FILE, "text/plain");
    } else {
      request->send(404);
    }
  });

  webServer.on("/api", HTTP_GET, [](AsyncWebServerRequest* request) {
    AsyncJsonResponse* response = new AsyncJsonResponse();
    JsonObject root = response->getRoot();

    std::string base = "http://";
    base += espConnect.getIPAddress().toString().c_str();
    base += "/api";

    root["config"] = base + "/config";
    root["config/backup"] = base + "/config/backup";
    root["debug"] = base + "/debug";
    root["grid"] = base + "/grid";
    root["logs"] = base + YASOLR_LOG_FILE;
    root["router"] = base + "/router";
    root["system"] = base + "/system";

    response->setLength();
    request->send(response);
  });
}

void yasolr_init_web_server() {
  ESP_LOGI(TAG, "Initialize web server");

  // Middleware
  if (config.getString(KEY_ADMIN_PASSWORD)[0] != '\0') {
    AsyncAuthenticationMiddleware* authMiddleware = new AsyncAuthenticationMiddleware();
    authMiddleware->setAuthType(AsyncAuthType::AUTH_DIGEST);
    authMiddleware->setRealm("YaSolR");
    authMiddleware->setUsername(YASOLR_ADMIN_USERNAME);
    authMiddleware->setPassword(config.getString(KEY_ADMIN_PASSWORD));
    authMiddleware->generateHash();
    webServer.addMiddleware(authMiddleware);
  }

  rewrites();
  routes();
  rest_api();

  WebSerial.begin(&webServer, "/console");
}
