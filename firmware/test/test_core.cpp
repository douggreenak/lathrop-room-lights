#include "../src/core.h"
#include <cstdio>
#include <cstring>
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static Period P(const char* n, int s, int e) { Period p; strcpy(p.name, n); p.start = s; p.end = e; return p; }
int main() {
  Period ps[] = { P("P1", 8*60, 8*60+50), P("P2", 8*60+55, 9*60+45), P("P3", 9*60+50, 10*60+40), P("Late", 11*60+50, 13*60+5) };
  int n = 4;
  CHECK(findPeriod(ps, n, 7*60+59) == -1);
  CHECK(findPeriod(ps, n, 8*60) == 0);
  CHECK(findPeriod(ps, n, 8*60+49) == 0);
  CHECK(findPeriod(ps, n, 8*60+50) == -1);   // passing time
  CHECK(findPeriod(ps, n, 9*60+50) == 2);
  // Normal mode, P1 = 8:00-8:50
  const Period* p = &ps[0];
  CHECK(lightLetter('w', p, 8*60)      == 'e');  // first 10 min purple
  CHECK(lightLetter('w', p, 8*60+9)    == 'e');
  CHECK(lightLetter('w', p, 8*60+10)   == 'w');
  CHECK(lightLetter('w', p, 8*60+39)   == 'w');
  CHECK(lightLetter('w', p, 8*60+40)   == 'e');  // last 10 min purple
  CHECK(lightLetter('w', p, 8*60+44)   == 'e');
  CHECK(lightLetter('w', p, 8*60+45)   == 'r');  // 5 min yellow
  CHECK(lightLetter('w', p, 8*60+47)   == 'r');
  CHECK(lightLetter('w', p, 8*60+48)   == 't');  // last 2 min red
  CHECK(lightLetter('w', p, 8*60+49)   == 't');
  // Period crossing an hour boundary (the old code had special cases for this)
  const Period* q = &ps[3];  // 11:50-13:05
  CHECK(lightLetter('w', q, 11*60+55)  == 'e');
  CHECK(lightLetter('w', q, 12*60+30)  == 'w');
  CHECK(lightLetter('w', q, 12*60+55)  == 'e');
  CHECK(lightLetter('w', q, 13*60)     == 'r');
  CHECK(lightLetter('w', q, 13*60+3)   == 't');
  // Outside class
  CHECK(lightLetter('w', nullptr, 8*60+52) == 'u');
  CHECK(lightLetter('e', nullptr, 8*60+52) == 'u');
  // No-pass mode
  CHECK(lightLetter('e', p, 8*60+20)   == 'e');
  CHECK(lightLetter('e', p, 8*60+45)   == 'r');
  CHECK(lightLetter('e', p, 8*60+48)   == 't');
  // Manual modes pass through
  CHECK(lightLetter('s', p, 8*60+48)   == 's');
  CHECK(lightLetter('j', nullptr, 0)   == 'j');
  // Per-light frames
  uint32_t rgb = 0;
  CHECK(parseHex6("FF00AA", rgb) && rgb == 0xFF00AA);
  CHECK(parseHex6("ffffff", rgb) && rgb == 0xFFFFFF);
  CHECK(!parseHex6("FFFFF", rgb));
  CHECK(!parseHex6("GGGGGG", rgb));
  CHECK(!parseHex6("", rgb));
  char f[48];
  int len = formatMegaFrame(f, sizeof f, 26, 12, 5, 0x0A0B0C);
  CHECK(len > 0 && strcmp(f, "L26 12 5 0A0B0C\n") == 0 && len == (int)strlen(f));
  CHECK(formatMegaFrame(f, sizeof f, 1, 0, 1, 0) == 0);      // pin 1 is the serial line
  CHECK(formatMegaFrame(f, sizeof f, 70, 0, 1, 0) == 0);
  CHECK(formatMegaFrame(f, sizeof f, 26, -1, 1, 0) == 0);
  CHECK(formatMegaFrame(f, sizeof f, 26, 0, 0, 0) == 0);
  CHECK(formatMegaFrame(f, 8, 26, 0, 1, 0) == 0);            // too small a buffer
  printf(fails ? "%d FAILED\n" : "all tests passed\n", fails);
  return fails != 0;
}
