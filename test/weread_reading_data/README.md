# WeRead reading data and batch pagination contracts

Run after PlatformIO has installed ArduinoJson for the device target:

```sh
c++ -std=c++20 -I. -I.pio/libdeps/metalio_eink4/ArduinoJson/src \
  test/weread_reading_data/test_reading_data.cpp -o /tmp/weread-reading-data-test
/tmp/weread-reading-data-test
```

Checks seconds (including sub-hour values), independent overall/month/week
periods, the weekly rank object, readStat counts, audiobook rankings, placeholder
categories, missing/error/upgrade responses, hidden rankings, and full traversal
of batches with 0, 1, 4, 5, 10, 12 and 17 books, plus bounded rapid-turn input,
latest-direction wins, menu cancellation and warning cooldown. Assertions must remain enabled.
