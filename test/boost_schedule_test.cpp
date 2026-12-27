// SPDX-License-Identifier: GPL-3.0-or-later
#include "../include/yasolr_boost_schedule.h"

#include <cassert>
#include <cstdlib>

static_assert(YaSolR::boostScheduleValid("22:00", "02:00", "06:00", "08:00", true));
static_assert(YaSolR::boostScheduleValid("22:00", "02:00", "02:00", "22:00", true));
static_assert(!YaSolR::boostScheduleValid("22:00", "02:00", "01:59", "03:00", true));
static_assert(!YaSolR::boostScheduleValid("22:00", "02:00", "21:59", "22:01", true));
static_assert(!YaSolR::boostScheduleValid("06:00", "08:00", "23:00", "07:00", true));
static_assert(!YaSolR::boostScheduleValid("06:00", "08:00", "07:00", "09:00", true));
static_assert(YaSolR::boostScheduleValid("06:00", "08:00", "07:00", "09:00", false));
static_assert(!YaSolR::boostScheduleValid("06:00", "08:00", "09:00", "09:00", false));
static_assert(YaSolR::boostScheduleMinutes("") == -1);
static_assert(YaSolR::boostScheduleMinutes("2") == -1);

constexpr bool overlapRegression() {
  for (int a = 0; a < 24; a += 4) {
    for (int b = 0; b < 24; b += 4) {
      for (int c = 0; c < 24; c += 4) {
        for (int d = 0; d < 24; d += 4) {
          if (a == b || c == d)
            continue;
          char start1[] = {char('0' + a / 10), char('0' + a % 10), ':', '0', '0', '\0'};
          char end1[] = {char('0' + b / 10), char('0' + b % 10), ':', '0', '0', '\0'};
          char start2[] = {char('0' + c / 10), char('0' + c % 10), ':', '0', '0', '\0'};
          char end2[] = {char('0' + d / 10), char('0' + d % 10), ':', '0', '0', '\0'};
          bool overlap = false;
          for (int hour = 0; hour < 24; ++hour) {
            const bool inFirst = a < b ? hour >= a && hour < b : hour >= a || hour < b;
            const bool inSecond = c < d ? hour >= c && hour < d : hour >= c || hour < d;
            overlap |= inFirst && inSecond;
          }
          if (YaSolR::boostScheduleValid(start1, end1, start2, end2, true) == overlap)
            return false;
        }
      }
    }
  }
  return true;
}
static_assert(overlapRegression());

constexpr bool cancellationRegression() {
  const uint32_t first = 1037322;
  const uint32_t second = first | YaSolR::BOOST_SCHEDULE_SECOND_WINDOW;
  auto state = YaSolR::BoostScheduleCancellations::fromStored(first, 0, false);
  if (!state.contains(first) || state.contains(second))
    return false;
  state.cancel(second);
  if (!state.contains(first) || !state.contains(second))
    return false;
  state.pending = true;
  state.resolve(second + 1);
  if (state.pending || !state.contains(first) || !state.contains(second + 1))
    return false;
  auto legacy = YaSolR::BoostScheduleCancellations::fromStored(UINT32_MAX, 0, false);
  legacy.resolve(second);
  return !legacy.pending && !legacy.contains(first) && legacy.contains(second);
}
static_assert(cancellationRegression());

static time_t date(int year, int month, int day, int hour, int minute, int second = 0, int dst = -1) {
  tm value = {};
  value.tm_year = year - 1900;
  value.tm_mon = month - 1;
  value.tm_mday = day;
  value.tm_hour = hour;
  value.tm_min = minute;
  value.tm_sec = second;
  value.tm_isdst = dst;
  return mktime(&value);
}

int main() {
#ifdef _WIN32
  _putenv_s("TZ", "UTC0");
  _tzset();
#else
  setenv("TZ", "UTC0", 1);
  tzset();
#endif
  using YaSolR::boostScheduleMinutes;
  using YaSolR::boostScheduleValid;
  using YaSolR::boostScheduleWindow;
  using YaSolR::boostScheduleWindows;
  assert(boostScheduleMinutes("23:59") == 1439);
  assert(boostScheduleMinutes("24:00") == -1);
  assert(boostScheduleMinutes("12:60") == -1);
  assert(boostScheduleMinutes("2:00") == -1);
  assert(boostScheduleMinutes("12:00:00") == -1);
  assert(boostScheduleValid("22:00", "02:00", "06:00", "08:00", true));
  assert(boostScheduleValid("22:00", "02:00", "02:00", "22:00", true));
  assert(!boostScheduleValid("22:00", "02:00", "01:59", "03:00", true));
  assert(!boostScheduleValid("22:00", "02:00", "21:59", "22:01", true));
  assert(!boostScheduleValid("06:00", "08:00", "23:00", "07:00", true));
  assert(!boostScheduleValid("06:00", "08:00", "07:00", "09:00", true));
  assert(boostScheduleValid("06:00", "08:00", "07:00", "09:00", false));
  assert(!boostScheduleValid("06:00", "08:00", "09:00", "09:00", false));

  assert(boostScheduleWindow(date(2026, 12, 4, 5, 59), "06:00", "08:00").id == 0);
  const auto start = boostScheduleWindow(date(2026, 12, 4, 6, 0), "06:00", "08:00");
  assert(start.id != 0 && start.remainingSeconds == 7200);
  assert(boostScheduleWindow(date(2026, 12, 4, 7, 59, 59), "06:00", "08:00").remainingSeconds == 1);
  assert(boostScheduleWindow(date(2026, 12, 4, 8, 0), "06:00", "08:00").id == 0);
  assert(boostScheduleWindow(date(2026, 12, 4, 6, 0), "06:00", "06:00").id == 0);

  const auto evening = boostScheduleWindow(date(2026, 12, 31, 23, 0), "22:00", "02:00");
  const auto morning = boostScheduleWindow(date(2027, 1, 1, 1, 30), "22:00", "02:00");
  assert(evening.id != 0 && evening.id == morning.id);
  assert(evening.remainingSeconds == 10800 && morning.remainingSeconds == 1800);
  assert(boostScheduleWindow(date(2027, 1, 1, 2, 0), "22:00", "02:00").id == 0);
  assert(boostScheduleWindow(date(2027, 1, 1, 22, 0), "22:00", "02:00").id != evening.id);
  const auto secondWindow = boostScheduleWindows(date(2027, 1, 1, 6, 0), "22:00", "02:00", "06:00", "08:00", true);
  assert(secondWindow.id == (boostScheduleWindow(date(2027, 1, 1, 6, 0), "06:00", "08:00").id | YaSolR::BOOST_SCHEDULE_SECOND_WINDOW));
  assert(boostScheduleWindows(date(2027, 1, 1, 6, 0), "22:00", "02:00", "06:00", "08:00", false).id == 0);
  assert(boostScheduleWindows(date(2027, 1, 1, 1, 0), "22:00", "02:00", "01:00", "03:00", true).id == 0);

#ifdef _WIN32
  _putenv_s("TZ", "EST5EDT");
  _tzset();
#else
  setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
  tzset();
#endif
  const time_t first = date(2026, 11, 1, 1, 15, 0, 1);
  const time_t second = date(2026, 11, 1, 1, 15, 0, 0);
  assert(second - first == 3600);
  assert(boostScheduleWindow(first, "01:00", "01:30").remainingSeconds == 900);
  assert(boostScheduleWindow(second, "01:00", "01:30").remainingSeconds == 900);
  assert(boostScheduleWindow(date(2026, 3, 8, 1, 45, 0, 0), "01:00", "02:30").remainingSeconds == 900);
}
