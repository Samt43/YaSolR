// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstring>
#include <ctime>
#include <initializer_list>

namespace YaSolR {
  struct BoostScheduleWindow {
    uint32_t id = 0;
    uint32_t remainingSeconds = 0;
  };

  constexpr int boostScheduleMinutes(const char* value) {
    if (!value || value[0] < '0' || value[0] > '9' || value[1] < '0' || value[1] > '9' ||
        value[2] != ':' || value[3] < '0' || value[3] > '9' ||
        value[4] < '0' || value[4] > '9' || value[5] != '\0')
      return -1;
    const int hours = (value[0] - '0') * 10 + value[1] - '0';
    const int minutes = (value[3] - '0') * 10 + value[4] - '0';
    return hours < 24 && minutes < 60 ? hours * 60 + minutes : -1;
  }

  constexpr bool boostScheduleValid(const char* start1, const char* end1,
                                    const char* start2, const char* end2, bool enabled2) {
    const int a = boostScheduleMinutes(start1);
    const int b = boostScheduleMinutes(end1);
    const int c = boostScheduleMinutes(start2);
    const int d = boostScheduleMinutes(end2);
    if (a < 0 || b < 0 || c < 0 || d < 0 || a == b || c == d)
      return false;
    if (!enabled2)
      return true;
    const int firstLength = (b - a + 1440) % 1440;
    const int secondLength = (d - c + 1440) % 1440;
    const int secondOffset = (c - a + 1440) % 1440;
    return secondOffset >= firstLength && secondOffset + secondLength <= 1440;
  }

  constexpr uint32_t BOOST_SCHEDULE_SECOND_WINDOW = 0x80000000UL;

  struct BoostScheduleCancellations {
    uint32_t first = 0;
    uint32_t second = 0;
    bool pending = false;

    static constexpr BoostScheduleCancellations fromStored(uint32_t first, uint32_t second, bool pending) {
      return first == UINT32_MAX ? BoostScheduleCancellations{0, second, true}
                                 : BoostScheduleCancellations{first, second, pending};
    }

    constexpr void cancel(uint32_t window) {
      if (!window)
        return;
      if (window & BOOST_SCHEDULE_SECOND_WINDOW)
        second = window;
      else
        first = window;
    }

    constexpr bool contains(uint32_t window) const {
      return window && ((window & BOOST_SCHEDULE_SECOND_WINDOW) ? second : first) == window;
    }

    constexpr void resolve(uint32_t window) {
      if (pending) {
        cancel(window);
        pending = false;
      }
    }
  };

  inline bool boostScheduleLocalTime(time_t value, tm& result) {
#ifdef _WIN32
    return localtime_s(&result, &value) == 0;
#else
    return localtime_r(&value, &result) != nullptr;
#endif
  }

  inline BoostScheduleWindow boostScheduleWindow(time_t now, const char* start, const char* end) {
    const int startMinutes = boostScheduleMinutes(start);
    const int endMinutes = boostScheduleMinutes(end);
    if (now <= 0 || startMinutes < 0 || endMinutes < 0 || startMinutes == endMinutes)
      return {};

    tm local;
    if (!boostScheduleLocalTime(now, local))
      return {};
    const int currentMinutes = local.tm_hour * 60 + local.tm_min;
    const bool overnight = startMinutes > endMinutes;
    if (!(overnight ? currentMinutes >= startMinutes || currentMinutes < endMinutes
                    : currentMinutes >= startMinutes && currentMinutes < endMinutes))
      return {};

    tm startDay = local;
    startDay.tm_hour = 12;
    startDay.tm_min = 0;
    startDay.tm_sec = 0;
    startDay.tm_isdst = -1;
    if (overnight && currentMinutes < endMinutes)
      --startDay.tm_mday;
    if (mktime(&startDay) == static_cast<time_t>(-1))
      return {};

    tm endDay = local;
    endDay.tm_hour = 12;
    endDay.tm_min = 0;
    endDay.tm_sec = 0;
    endDay.tm_isdst = -1;
    if (overnight && currentMinutes >= startMinutes)
      ++endDay.tm_mday;
    if (mktime(&endDay) == static_cast<time_t>(-1))
      return {};

    time_t endTimestamp = 0;
    time_t afterGap = 0;
    for (int dst : {-1, 0, 1}) {
      tm endTime = endDay;
      endTime.tm_hour = endMinutes / 60;
      endTime.tm_min = endMinutes % 60;
      endTime.tm_sec = 0;
      endTime.tm_isdst = dst;
      const time_t candidate = mktime(&endTime);
      if (candidate <= now)
        continue;
      if (endTime.tm_year == endDay.tm_year && endTime.tm_yday == endDay.tm_yday &&
          endTime.tm_hour * 60 + endTime.tm_min == endMinutes) {
        if (!endTimestamp || candidate < endTimestamp)
          endTimestamp = candidate;
      } else if (endTime.tm_year > endDay.tm_year ||
                 (endTime.tm_year == endDay.tm_year && endTime.tm_yday > endDay.tm_yday) ||
                 (endTime.tm_year == endDay.tm_year && endTime.tm_yday == endDay.tm_yday &&
                  endTime.tm_hour * 60 + endTime.tm_min > endMinutes)) {
        if (!afterGap || candidate < afterGap)
          afterGap = candidate;
      }

    }

    if (!endTimestamp && afterGap) {
      time_t low = now + 1;
      time_t high = afterGap;
      while (low < high) {
        const time_t mid = low + (high - low) / 2;
        tm atMid;
        if (!boostScheduleLocalTime(mid, atMid))
          return {};
        const bool reachedEnd = atMid.tm_year > endDay.tm_year ||
                                (atMid.tm_year == endDay.tm_year && atMid.tm_yday > endDay.tm_yday) ||
                                (atMid.tm_year == endDay.tm_year && atMid.tm_yday == endDay.tm_yday &&
                                 atMid.tm_hour * 60 + atMid.tm_min >= endMinutes);
        if (reachedEnd)
          high = mid;
        else
          low = mid + 1;
      }
      endTimestamp = low;
    }
    if (endTimestamp <= now)
      return {};

    return {static_cast<uint32_t>((startDay.tm_year + 1900) * 512 + startDay.tm_yday + 1),
            static_cast<uint32_t>(endTimestamp - now)};
  }

  inline BoostScheduleWindow boostScheduleWindows(time_t now, const char* start1, const char* end1,
                                                   const char* start2, const char* end2, bool enabled2) {
    if (!boostScheduleValid(start1, end1, start2, end2, enabled2))
      return {};
    BoostScheduleWindow window = boostScheduleWindow(now, start1, end1);
    if (!window.id && enabled2) {
      window = boostScheduleWindow(now, start2, end2);
      if (window.id)
        window.id |= BOOST_SCHEDULE_SECOND_WINDOW;
    }
    return window;
  }
}
