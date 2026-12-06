// SPDX-License-Identifier: GPL-3.0-or-later
#include "../include/yasolr_zero_cross_frequency.h"

extern "C" int test_zero_cross_frequency() {
  YaSolR::ZeroCrossFrequency measurement;
  uint32_t now = UINT32_MAX - 100000;
  measurement.onRisingEdge(now);
  if (measurement.period(now) != 0)
    return 1;
  for (int i = 0; i < 32; ++i)
    measurement.onRisingEdge(now += 10000);
  if (measurement.period(now) != 10000)
    return 2;
  for (int i = 0; i < 32; ++i)
    measurement.onRisingEdge(now += 10100);
  if (measurement.period(now) != 10100)
    return 3;
  if (measurement.period(now + 1000001) != 0)
    return 4;
  measurement.onRisingEdge(now += 2000000);
  if (measurement.period(now) != 0)
    return 5;
  for (int i = 0; i < 32; ++i)
    measurement.onRisingEdge(now += 20000);
  if (measurement.period(now) != 20000)
    return 6;
  for (int i = 0; i < 32; ++i)
    measurement.onRisingEdge(now += i % 2 ? 16666 : 16668);
  if (measurement.period(now) != 16667)
    return 7;
  measurement.onRisingEdge(now += 1000);
  if (measurement.period(now) != 0)
    return 8;
  measurement.reset();
  return measurement.period(now) == 0 ? 0 : 9;
}
