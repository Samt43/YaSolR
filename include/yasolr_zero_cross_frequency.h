// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

namespace YaSolR {
  class ZeroCrossFrequency {
    public:
      void reset() {
        _hasEdge = false;
        _lastEdge = 0;
        _sum = 0;
        _count = 0;
        _averagePeriod = 0;
      }

      __attribute__((always_inline)) inline void onRisingEdge(uint32_t now) {
        if (_hasEdge) {
          const uint32_t elapsed = now - _lastEdge;
          if (elapsed < MIN_PERIOD_US || elapsed > MAX_PERIOD_US) {
            _sum = 0;
            _count = 0;
            _averagePeriod = 0;
          } else {
            _sum += elapsed;
            if (++_count == SAMPLE_COUNT) {
              _averagePeriod = _sum / SAMPLE_COUNT;
              _sum = 0;
              _count = 0;
            }
          }
        }
        _lastEdge = now;
        _hasEdge = true;
      }

      uint32_t period(uint32_t now) const {
        return _hasEdge && now - _lastEdge <= STALE_AFTER_US ? _averagePeriod : 0;
      }

    private:
      static constexpr uint32_t MIN_PERIOD_US = 7500;
      static constexpr uint32_t MAX_PERIOD_US = 23000;
      static constexpr uint32_t STALE_AFTER_US = 1000000;
      static constexpr uint8_t SAMPLE_COUNT = 32;

      uint32_t _lastEdge = 0;
      uint32_t _sum = 0;
      uint32_t _averagePeriod = 0;
      uint8_t _count = 0;
      bool _hasEdge = false;
  };
}
