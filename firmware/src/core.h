// Pure schedule/mode logic. No Arduino dependencies, so it can be unit-tested on a computer.
#pragma once
#include <stdint.h>

struct Period {
  char name[16];
  int16_t start;  // minutes since midnight
  int16_t end;    // minutes since midnight (exclusive)
};

// Index of the period containing `now` (minutes since midnight), or -1.
inline int findPeriod(const Period* p, int n, int now) {
  for (int i = 0; i < n; i++)
    if (now >= p[i].start && now < p[i].end) return i;
  return -1;
}

// Letters sent to the lights (same protocol as the old Pi -> Arduino link):
//   w normal, e purple no-pass, r yellow warning, t red warning, u rainbow (no class in session)
// Any other letter is a fixed manual mode and is returned unchanged.
//
// `mode` is the selected mode: 'w' = automatic normal, 'e' = automatic no-pass.
inline char lightLetter(char mode, const Period* cur, int now) {
  if (mode != 'w' && mode != 'e') return mode;
  if (!cur) return 'u';
  int remaining = cur->end - now;
  if (remaining <= 2) return 't';
  if (remaining <= 5) return 'r';
  if (mode == 'e') return 'e';
  // Normal mode: purple no-pass for the first and last 10 minutes of class
  if (now < cur->start + 10 || remaining <= 10) return 'e';
  return 'w';
}
