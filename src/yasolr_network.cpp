// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Copyright (C) Mathieu Carbou
 */
#include <yasolr.h>
#ifdef YASOLR_F1ATB_ESPNOW
  #include <esp_wifi.h>
#endif

#ifdef YASOLR_F1ATB_ESPNOW
static constexpr uint8_t f1atbChannel = 11;

static Mycila::Task f1atbNetworkTask("F1ATB Network", []() {
  static Mycila::ESPConnect::State previous = Mycila::ESPConnect::State::NETWORK_DISABLED;
  static bool receiverReady = false;
  static bool channelWarning = false;
  const auto state = espConnect.getState();
  if (state != previous) {
    receiverReady = false;
    channelWarning = false;
    previous = state;
  }

  if (WiFi.getMode() == WIFI_OFF)
    return;

  uint8_t channel = 0;
  wifi_second_chan_t secondary;
  if (esp_wifi_get_channel(&channel, &secondary) != ESP_OK)
    return;
  if ((state == Mycila::ESPConnect::State::PORTAL_STARTED ||
       state == Mycila::ESPConnect::State::AP_STARTED) &&
      WiFi.status() != WL_CONNECTED && WiFi.scanComplete() != WIFI_SCAN_RUNNING && channel != f1atbChannel) {
    const esp_err_t result = esp_wifi_set_channel(f1atbChannel, WIFI_SECOND_CHAN_NONE);
    if (result != ESP_OK) {
      if (!channelWarning)
        ESP_LOGW(TAG, "Unable to set F1ATB channel %u: %s; retrying", f1atbChannel, esp_err_to_name(result));
      channelWarning = true;
    } else {
      channelWarning = false;
      ESP_LOGI(TAG, "F1ATB radio set to channel %u", f1atbChannel);
    }
  } else if (state == Mycila::ESPConnect::State::NETWORK_CONNECTED && channel != f1atbChannel && !channelWarning) {
    ESP_LOGW(TAG, "WiFi uses channel %u; F1ATB ESP-NOW defaults to channel %u", channel, f1atbChannel);
    channelWarning = true;
  }
  if (!receiverReady)
    receiverReady = yasolr_start_f1atb_receiver();
});
#endif

static Mycila::Task networkStartTask("Network Start", Mycila::Task::Type::ONCE, []() {
  ESP_LOGI(TAG, "Enable Network Services");

  // Web server
  ESP_LOGI(TAG, "Enable Web Server");
  webServer.begin();
  webServer.onNotFound([](AsyncWebServerRequest* request) {
    request->send(404);
  });

  if (!config.get<bool>(KEY_ENABLE_AP_MODE)) {
    // NTP
    ESP_LOGI(TAG, "Enable NTP");
    Mycila::NTP.sync(config.getString(KEY_NTP_SERVER));

    // mDNS
    ESP_LOGI(TAG, "Enable mDNS");
    MDNS.begin(espConnect.getConfig().hostname.c_str());
    MDNS.addService("http", "tcp", 80);

    if (jsyRemoteTask)
      jsyRemoteTask->resume();

    if (shellyLnmTask)
      shellyLnmTask->resume();

    if (victronConnectTask) {
      victronConnectTask->resume();
    }

    if (froniusConnectTask) {
      froniusConnectTask->resume();
    }

    if (mqttConnectTask)
      mqttConnectTask->resume(10000); // delay mqtt startup by 10 seconds to let other services start first in order to avoid too much memory consumption at once
  }
});

void yasolr_init_network() {
  ESP_LOGI(TAG, "Initialize networking");

  // NTP
  Mycila::NTP.setTimeZone(config.getString(KEY_NTP_TIMEZONE));

  // Network Manager
  Mycila::ESPConnect::Config espConnectConfig;
  espConnectConfig.hostname = config.getString(KEY_HOSTNAME);
  espConnectConfig.apMode = config.get<bool>(KEY_ENABLE_AP_MODE);
  espConnectConfig.wifiBSSID = config.getString(KEY_WIFI_BSSID);
  espConnectConfig.wifiSSID = config.getString(KEY_WIFI_SSID);
  espConnectConfig.wifiPassword = config.getString(KEY_WIFI_PASSWORD);
  espConnectConfig.ipConfig.ip.fromString(config.getString(KEY_NET_IP));
  espConnectConfig.ipConfig.gateway.fromString(config.getString(KEY_NET_GATEWAY));
  espConnectConfig.ipConfig.subnet.fromString(config.getString(KEY_NET_SUBNET));
  espConnectConfig.ipConfig.dns.fromString(config.getString(KEY_NET_DNS));
#ifdef YASOLR_F1ATB_ESPNOW
  WiFi.onEvent([](arduino_event_id_t) {
    const esp_err_t result = esp_wifi_set_channel(f1atbChannel, WIFI_SECOND_CHAN_NONE);
    if (result != ESP_OK)
      ESP_LOGW(TAG, "Unable to set initial F1ATB channel %u: %s", f1atbChannel, esp_err_to_name(result));
  }, ARDUINO_EVENT_WIFI_STA_START);
#endif
  espConnect.setAutoRestart(true);
  espConnect.setBlocking(false);
  espConnect.begin(Mycila::AppInfo.defaultHostname.c_str(), config.getString(KEY_ADMIN_PASSWORD), espConnectConfig);

  espConnect.listen([](Mycila::ESPConnect::State previous, Mycila::ESPConnect::State state) {
    ESP_LOGI(TAG, "NetworkState: %s => %s", espConnect.getStateName(previous), espConnect.getStateName(state));
    switch (state) {
      case Mycila::ESPConnect::State::NETWORK_DISABLED:
        ESP_LOGW(TAG, "Disabled Network!");
        break;
      case Mycila::ESPConnect::State::AP_STARTING:
        ESP_LOGI(TAG, "Starting Access Point %s", espConnect.getAccessPointSSID().c_str());
        break;
      case Mycila::ESPConnect::State::AP_STARTED:
        ESP_LOGI(TAG, "Access Point %s started with IP address %s", espConnect.getWiFiSSID().c_str(), espConnect.getIPAddress().toString().c_str());
        networkStartTask.resume();
        break;
      case Mycila::ESPConnect::State::NETWORK_CONNECTING:
        ESP_LOGI(TAG, "Connecting to network");
        break;
      case Mycila::ESPConnect::State::NETWORK_CONNECTED:
        ESP_LOGI(TAG, "Connected to network!");
        ESP_LOGI(TAG, "IP Address: %s", espConnect.getIPAddress().toString().c_str());
        ESP_LOGI(TAG, "Hostname: %s", espConnect.getConfig().hostname.c_str());
        if (espConnect.getWiFiSSID().length()) {
          ESP_LOGI(TAG, "WiFi SSID: %s", espConnect.getWiFiSSID().c_str());
        }
        networkStartTask.resume();
        break;
      case Mycila::ESPConnect::State::NETWORK_TIMEOUT:
        ESP_LOGW(TAG, "Unable to connect to any network!");
        break;
      case Mycila::ESPConnect::State::NETWORK_DISCONNECTED:
        ESP_LOGW(TAG, "Disconnected!");
        break;
      case Mycila::ESPConnect::State::NETWORK_RECONNECTING:
        ESP_LOGI(TAG, "Trying to reconnect");
        break;
      case Mycila::ESPConnect::State::PORTAL_STARTING:
        ESP_LOGI(TAG, "Starting Captive Portal %s for %" PRIu32 " seconds", espConnect.getAccessPointSSID().c_str(), espConnect.getCaptivePortalTimeout());
        break;
      case Mycila::ESPConnect::State::PORTAL_STARTED:
        ESP_LOGI(TAG, "Captive Portal started at %s", espConnect.getWiFiSSID().c_str());
        break;
      case Mycila::ESPConnect::State::PORTAL_COMPLETE: {
        if (espConnect.getConfig().apMode) {
          ESP_LOGI(TAG, "Captive Portal: Access Point configured");
          config.set<bool>(KEY_ENABLE_AP_MODE, true);
        } else {
          ESP_LOGI(TAG, "Captive Portal: WiFi configured");
          ESP_LOGI(TAG, "WiFi SSID: %s", espConnect.getConfig().wifiSSID.c_str());
          config.set<bool>(KEY_ENABLE_AP_MODE, false);
          config.setString(KEY_WIFI_SSID, espConnect.getConfig().wifiSSID);
          config.setString(KEY_WIFI_PASSWORD, espConnect.getConfig().wifiPassword);
        }
        break;
      }
      case Mycila::ESPConnect::State::PORTAL_TIMEOUT:
        ESP_LOGW(TAG, "Captive Portal: timed out.");
        break;
      default:
        break;
    }
  });

  if (config.get<bool>(KEY_ENABLE_DEBUG))
    networkStartTask.enableProfiling();

  coreTaskManager.addTask(networkStartTask);
#ifdef YASOLR_F1ATB_ESPNOW
  f1atbNetworkTask.setInterval(1000);
  coreTaskManager.addTask(f1atbNetworkTask);
#endif
}
