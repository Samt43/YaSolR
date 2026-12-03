#include <f1atb_measurements.h>

#include <cassert>
#include <limits>

int main() {
  F1ATB::Packet packet{};
  packet.magic = 0x31495855;
  packet.version = 2;
  packet.size = sizeof(packet);
  packet.wifiChannel = 3;
  packet.voltage = 230;
  packet.channels[0].power = 20;
  packet.channels[0].injection = 120;
  packet.channels[1].power = 600;
  F1ATB::Packet decoded{};
  const auto* bytes = reinterpret_cast<const uint8_t*>(&packet);
  assert(F1ATB::decode(bytes, sizeof(packet), decoded));
  assert(decoded.channels[0].power - decoded.channels[0].injection == -100);
  assert(decoded.channels[1].power == 600);
  assert(!F1ATB::decode(bytes, sizeof(packet) - 1, decoded));
  assert(!F1ATB::decode(nullptr, sizeof(packet), decoded));
  packet.magic = 0;
  assert(!F1ATB::decode(bytes, sizeof(packet), decoded));
  packet.magic = 0x31495855;
  packet.size = sizeof(packet) - 1;
  assert(!F1ATB::decode(bytes, sizeof(packet), decoded));
  packet.size = sizeof(packet);
  packet.version = 1;
  assert(!F1ATB::decode(bytes, sizeof(packet), decoded));
  packet.version = 2;
  packet.wifiChannel = 0;
  assert(!F1ATB::decode(bytes, sizeof(packet), decoded));
  packet.wifiChannel = 3;
  packet.channels[1].current = std::numeric_limits<double>::quiet_NaN();
  assert(!F1ATB::decode(bytes, sizeof(packet), decoded));
  packet.channels[1].current = -1;
  assert(!F1ATB::decode(bytes, sizeof(packet), decoded));
  packet.channels[1].current = 0;
  packet.channels[0].energy = 2147483648.0;
  assert(!F1ATB::decode(bytes, sizeof(packet), decoded));
}
