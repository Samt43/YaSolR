// SPDX-License-Identifier: GPL-3.0-or-later
#include "../include/yasolr_boost_schedule.h"

#include <cassert>
#include <cstdlib>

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
  using YaSolR::boostScheduleWindow;
  assert(boostScheduleMinutes("23:59") == 1439);
  assert(boostScheduleMinutes("24:00") == -1);
  assert(boostScheduleMinutes("12:60") == -1);
  assert(boostScheduleMinutes("2:00") == -1);
  assert(boostScheduleMinutes("12:00:00") == -1);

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
