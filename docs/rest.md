# REST API

## `/api/live` (WebSocket)

Connect to `ws://<esp-ip>/api/live` for a read-only JSON snapshot every second.
The upgrade uses the same authentication as the REST API. Browser clients must
connect from the same host and port. No subscription message is needed.

Each text frame contains `router`, `grid`, `solar`, `time`, `system` and
`warnings`, matching the corresponding GET responses (`solar` uses
`/api/f1atb/solar`). Commands and configuration still use HTTP.

## `/api`

List all available endpoints

```bash
curl -X GET http://<esp-ip>/api
```

```json
{
  "config": "http://192.168.125.123/api/config",
  "config/backup": "http://192.168.125.123/api/config/backup",
  "grid": "http://192.168.125.123/api/grid",
  "router": "http://192.168.125.123/api/router",
  "system": "http://192.168.125.123/api/system",
  "system/reset": "http://192.168.125.123/api/system/reset",
  "system/restart": "http://192.168.125.123/api/system/restart"
}
```

## `/api/config`

Configuration view, update, backup and restore

```bash
curl -X GET http://<esp-ip>/api/config
```

```json
{
  "admin_pwd": "",
  "ap_mode_enable": "false",
  "boost_duration": "4",
  "debug_enable": "true",
  "disp_angle": "0",
  "disp_enable": "true",
  "disp_speed": "3",
  "disp_type": "SH1106",
  "ds18_sys_enable": "true",
  "grid_freq": "50",
  "grid_pow_mqtt": "",
  "grid_volt_mqtt": "",
  "ha_disco_enable": "true",
  "ha_disco_topic": "homeassistant",
  "jsy_enable": "true",
  "lights_enable": "true",
  "mqtt_enable": "true",
  "mqtt_port": "1883",
  "mqtt_pub_itvl": "5",
  "mqtt_pwd": "********",
  "mqtt_secure": "false",
  "mqtt_server": "192.168.125.90",
  "mqtt_topic": "yasolr_a1c48",
  "mqtt_user": "homeassistant",
  "ntp_server": "pool.ntp.org",
  "ntp_timezone": "Europe/Paris",
  "o1_ab_enable": "false",
  "o1_ad_enable": "false",
  "o1_days": "sun,mon,tue,wed,thu,fri,sat",
  "o1_dim_enable": "true",
  "o1_dim_max_d": "4095",
  "o1_dim_max_t": "60",
  "o1_ds18_enable": "true",
  "o1_excess_ratio": "100",
  "o1_pzem_enable": "true",
  "o1_relay_enable": "true",
  "o1_relay_type": "NO",
  "o1_resistance": "24",
  "o1_temp_start": "50",
  "o1_temp_stop": "60",
  "o1_time_start": "22:00",
  "o1_time_stop": "06:00",
  "o2_ab_enable": "false",
  "o2_ad_enable": "false",
  "o2_days": "sun,mon,tue,wed,thu,fri,sat",
  "o2_dim_enable": "true",
  "o2_dim_max_d": "4095",
  "o2_dim_max_t": "60",
  "o2_ds18_enable": "true",
  "o2_excess_ratio": "100",
  "o2_pzem_enable": "true",
  "o2_relay_enable": "true",
  "o2_relay_type": "NO",
  "o2_resistance": "85",
  "o2_temp_start": "50",
  "o2_temp_stop": "60",
  "o2_time_start": "22:00",
  "o2_time_stop": "06:00",
  "pid_dmode": "1",
  "pid_icmode": "2",
  "pid_kd": "0.1",
  "pid_ki": "0.3",
  "pid_kp": "0.3",
  "pid_out_max": "10000",
  "pid_out_min": "-10000",
  "pid_pmode": "2",
  "pid_setpoint": "0",
  "pid_view_enable": "false",
  "pin_disp_scl": "22",
  "pin_disp_sda": "21",
  "pin_ds18": "4",
  "pin_jsy_rx": "16",
  "pin_jsy_tx": "17",
  "pin_lights_g": "0",
  "pin_lights_r": "15",
  "pin_lights_y": "2",
  "pin_o1_dim": "25",
  "pin_o1_ds18": "18",
  "pin_o1_relay": "32",
  "pin_o2_dim": "26",
  "pin_o2_ds18": "5",
  "pin_o2_relay": "33",
  "pin_pzem_rx": "14",
  "pin_pzem_tx": "27",
  "pin_relay1": "13",
  "pin_relay2": "12",
  "pin_zcd": "35",
  "relay1_enable": "true",
  "relay1_load": "0",
  "relay1_type": "NO",
  "relay2_enable": "true",
  "relay2_load": "0",
  "relay2_type": "NO",
  "shelly_lnm_addr": "239.255.53.96",
  "shelly_lnm_port": "53965",
  "udp_port": "53964",
  "wifi_pwd": "",
  "wifi_ssid": "IoT",
  "zcd_enable": "true"
}
```

```bash
# Configuration Update:
curl -X POST \
  -F "hostname=foobarbaz" \
  -F "admin_password=" \
  -F "ntp_server=fr.pool.ntp.org" \
  -F "ntp_timezone=Europe/Paris" \
  [...]
  http://<esp-ip>/api/config
```

## `/api/config/backup`

```bash
# Backup configuration config.txt:
curl -X GET http://<esp-ip>/api/config/backup
```

```bash
# Restore configuration config.txt:
curl -X POST -F "data=@./path/to/config.txt" http://<esp-ip>/api/config/restore
```

## `/api/grid`

Display grid electricity information

```bash
curl -X GET http://<esp-ip>/api/grid
```

```json
{
  "apparent_power": -782.8499756,
  "current": 3.253999949,
  "energy": 407.8739929,
  "energy_returned": 21.01000023,
  "frequency": 50.04000092,
  "online": true,
  "power": -10.9598999,
  "power_factor": 0.014,
  "voltage": 234.0771942
}
```

## `/api/diagnostics`

Returns PID configuration, runtime and statistics, system and task diagnostics,
grid and output details, GPIO chip capabilities, and diagnostics for available
meters, relays and sensors. Optional objects are omitted when their hardware is
unavailable. The `pins` object maps configuration keys to `pin`, `valid_input`
and `valid_output`; these flags do not validate board wiring or flash use.

```bash
curl -X GET http://<esp-ip>/api/diagnostics
```

## `/api/time`

GET returns the local time as `{"local":"HH:MM:SS"}` or `{"local":null}`
when the clock is unavailable. POST accepts an integer Unix timestamp in UTC
seconds, from 2000-01-01 through 2100-01-01 inclusive.

```bash
curl -X GET http://<esp-ip>/api/time
curl -X POST -F "timestamp=1735689600" http://<esp-ip>/api/time
```

Missing or invalid timestamps return 400; synchronization failure returns 500.
Setting the clock can activate scheduled heating. Clients should obtain
confirmation before synchronizing with the browser clock.

## `/api/router`

Show the router information and allows to control the relays, dimmers and bypass

Each output includes `auto_dimmer`, `auto_bypass`, `manual_bypass`,
`dimmer_available`, and `bypass_available` booleans. Bypass can be available
through an online dimmer even without a bypass relay. `harmonics`, when
available, contains odd-harmonic levels starting at H1, expressed as
percentages of the fundamental. Currents derived from RMS current and the
available spectrum are estimates, not measurements.
Standalone relay automatic modes are reported as `relay1_auto` and
`relay2_auto`.

```bash
curl -X GET http://<esp-ip>/api/router
```

```json
{
  "lights": "🟢 ⚫ ⚫",
  "boost_heat": {
    "active": false,
    "remaining_seconds": 0,
    "duration_hours": 4,
    "schedule_enabled": false,
    "schedule_start": "22:00",
    "schedule_end": "02:00",
    "schedule2_enabled": false,
    "schedule2_start": "06:00",
    "schedule2_end": "08:00"
  },
  "relay1": "off",
  "relay2": "off",
  "temperature": 24.5,
  "virtual_grid_power": -171.6903992,
  "measurements": {
    "apparent_power": 0,
    "current": 0,
    "energy": 0.810000002,
    "power": 0,
    "power_factor": 0,
    "resistance": 0,
    "voltage": 0,
    "voltage_dimmed": 0
  },
  "output1": {
    "state": "IDLE",
    "bypass": "off",
    "dimmer": "off",
    "duty_cycle": 0,
    "temperature": 24.25,
    "measurements": {
      "apparent_power": 0,
      "current": 0,
      "energy": 0,
      "power": 0,
      "power_factor": 0,
      "resistance": 0,
      "voltage": 0,
      "voltage_dimmed": 0
    }
  },
  "output2": {
    "state": "IDLE",
    "bypass": "off",
    "dimmer": "off",
    "duty_cycle": 0,
    "temperature": 0,
    "measurements": {
      "apparent_power": 0,
      "current": 0,
      "energy": 0,
      "power": 0,
      "power_factor": 0,
      "resistance": 0,
      "voltage": 0,
      "voltage_dimmed": 0
    }
  }
}
```

Boost Heat activates the configured output loads and standalone relays for the saved duration. The duration is configured with `boost_duration` (1–24 hours, default 4). It can run without grid/F1ATB measurements; an independent hardware over-temperature cutoff is required. Configured local temperature limits are enforced whenever readings are available; missing local temperature readings do not block Boost Heat. Outputs with a bypass relay can use it without zero-cross. A dimmer that requires zero-cross remains off if synchronization is unavailable, including when automatic control resumes; dimmer types that do not require zero-cross can still run. Normal router control endpoints return `409` while Boost Heat is active.

The HTML configuration page provides the duration, daily schedule switch,
and both windows, including the additional window 2 switch. Both windows
can also be configured through REST or MQTT.
The dashboard loads Configuration inline as a tab, without an iframe or a
full-page navigation. `/config` remains available as a standalone page.

```bash
# Start or stop Boost Heat
curl -X POST -F "state=on" http://<esp-ip>/api/router/boost-heat
curl -X POST -F "state=off" http://<esp-ip>/api/router/boost-heat
```

The optional daily Boost Heat schedule uses the configured local timezone and requires a valid synchronized clock. It supports two windows, repeated every day, including overnight windows. The daily schedule switch controls both windows; window 2 has an additional switch and is disabled by default. Existing window 1 settings and cancellations are retained on upgrade. Enabled windows must not overlap, including across midnight, but one may start exactly when the other ends.

Scheduled boosts resume on boot during a window and end at its configured end time; manual boosts retain their duration. Manual OFF and safety stops suppress only the current window, including across a reboot. If a scheduled start is rejected, it is not retried during that window.

Configure one setting per request. Times must be distinct and use `HH:MM` (00:00–23:59):

```bash
curl -X POST -F "start=22:00" http://<esp-ip>/api/router/boost-heat/schedule
curl -X POST -F "end=02:00" http://<esp-ip>/api/router/boost-heat/schedule
curl -X POST -F "enabled=true" http://<esp-ip>/api/router/boost-heat/schedule
curl -X POST -F "start2=06:00" http://<esp-ip>/api/router/boost-heat/schedule
curl -X POST -F "end2=08:00" http://<esp-ip>/api/router/boost-heat/schedule
curl -X POST -F "enabled2=true" http://<esp-ip>/api/router/boost-heat/schedule
```

Schedule writes through the generic configuration API, MQTT and configuration restore also reject invalid times and overlapping enabled windows. Disable window 2 before editing if an intermediate setting would overlap. A restore that would pass through an invalid schedule is rejected before applying any settings; adjust the current schedule first and retry. Schedule storage failures are reported, but a failed restore may have partially applied settings.

```bash
# Change relay state for a specific duration (duration is optional)
curl -X POST \
  -F "state=on" \
  http://<esp-ip>/api/router/relay1
```

```bash
# Set the duty cycle of the dimmer [0.0, 100.0]
curl -X POST \
  -F "duty_cycle=50.55" \
  http://<esp-ip>/api/router/output1/dimmer
```

```bash
# Change bypass relay state
curl -X POST \
  -F "state=on" \
  http://<esp-ip>/api/router/output1/bypass
```

## `/api/system`

System information: device, memory usage, network, application, router temperature, etc

```bash
curl -X GET http://<esp-ip>/api/system
```

```json
{
  "app": {
    "manufacturer": "Mathieu Carbou",
    "model": "Pro",
    "name": "YaSolR",
    "version": "main_7292f69_modified"
  },
  "device": {
    "boots": 540,
    "cores": 2,
    "cpu_freq": 240,
    "heap": {
      "total": 262380,
      "usage": 53.27999878,
      "used": 139788
    },
    "id": "A1C48",
    "model": "ESP32-D0WD",
    "revision": 301,
    "uptime": 42
  },
  "firmware": {
    "build": {
      "branch": "main",
      "hash": "7292f69",
      "timestamp": "2024-07-14T15:03:30.849885+00:00"
    },
    "debug": true,
    "filename": "YaSolR-main-pro-esp32-debug.bin"
  },
  "network": {
    "eth": {
      "ip_address": "0.0.0.0",
      "mac_address": ""
    },
    "hostname": "yasolr-a1c48",
    "ip_address": "192.168.125.123",
    "mac_address": "B0:B2:1C:0A:1C:48",
    "mode": "wifi",
    "ntp": "on",
    "wifi": {
      "bssid": "00:17:13:37:28:C0",
      "ip_address": "192.168.125.123",
      "mac_address": "B0:B2:1C:0A:1C:48",
      "quality": 100,
      "rssi": -30,
      "ssid": "IoT"
    }
  }
}
```

## `/api/system/reset`

```bash
# factory Reset
curl -X POST http://<esp-ip>/api/system/reset
```

## `/api/system/restart`

```bash
# System Reboot
curl -X POST http://<esp-ip>/api/system/restart
```

## `/api/system/safeboot`

```bash
# Reboot in SafeBoot mode
curl -X POST http://<esp-ip>/api/system/safeboot
```
