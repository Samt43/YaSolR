#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace F1ATB {
  struct Channel {
    double current, power, injection, apparentPower, powerFactor;
    double energy, injectionEnergy;
  };

  struct Packet {
    uint32_t magic;
    uint16_t version, size;
    uint32_t sequence, uptimeMs;
    uint8_t wifiChannel, reserved[7];
    double voltage;
    Channel channels[2];
  };

  static_assert(sizeof(double) == 8 && sizeof(Packet) == 144 &&
                offsetof(Packet, voltage) == 24 && offsetof(Packet, channels) == 32 &&
                sizeof(Channel) == 56, "Unexpected F1ATB packet layout");

  inline bool valid(double value) {
    return std::isfinite(value) && value >= 0.0 && value <= 2147483647.0;
  }

  inline bool decode(const uint8_t* data, size_t length, Packet& packet) {
    if (!data || length != sizeof(Packet))
      return false;
    std::memcpy(&packet, data, sizeof(packet));
    if (packet.magic != 0x31495855 || packet.version != 2 || packet.size != sizeof(Packet) ||
        packet.wifiChannel < 1 || packet.wifiChannel > 14 || !valid(packet.voltage))
      return false;
    for (const auto& channel : packet.channels) {
      if (!valid(channel.current) || !valid(channel.power) || !valid(channel.injection) ||
          !valid(channel.apparentPower) || !valid(channel.powerFactor) ||
          !valid(channel.energy) || !valid(channel.injectionEnergy))
        return false;
    }
    return true;
  }
}
