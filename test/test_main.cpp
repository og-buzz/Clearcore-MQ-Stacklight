// Host tests for the parts of ClearCoreStackLight that don't touch hardware.
// Build and run: make -C test
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ClearCoreStackLight/Breadcrumb.h"
#include "../ClearCoreStackLight/Light.h"
#include "../ClearCoreStackLight/Settings.h"
#include "../ClearCoreStackLight/Strip.h"
#include "../ClearCoreStackLight/Transition.h"

#include <algorithm>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                      \
    }                                                                  \
  } while (0)

using namespace sl;

static bool parse(const char* text, State* s) {
  char err[96];
  return parse_command(text, strlen(text), s, err, sizeof err);
}

static void desc_is(const char* text, const char* want) {
  static State s, back;
  char got[256];
  CHECK(parse(text, &s));
  describe(s, got, sizeof got);
  if (strcmp(got, want) != 0) {
    fprintf(stderr, "describe(%s) = %s, want %s\n", text, got, want);
    failures++;
  }
  CHECK(parse(got, &back));  // the description parses back to the same state
  CHECK(memcmp(&back, &s, sizeof s) == 0);
}

static void test_commands() {
  State s;
  CHECK(parse("GREEN", &s) && s.mode[kGreen] == kOn && s.mode[kRed] == kOff);
  CHECK(parse("red,fast", &s) && s.mode[kRed] == kFast);
  CHECK(parse(" Yellow , Slow ", &s) && s.mode[kRed] == kSlow && s.mode[kGreen] == kSlow && s.mode[kBlue] == kOff);
  CHECK(parse("ORANGE", &s) && s.mode[kRed] == kOn && s.mode[kGreen] == kOn);
  CHECK(parse("ALL,ON;ALARM,FAST", &s) && s.mode[kBlue] == kOn && s.mode[kAlarm] == kFast);
  CHECK(parse("ALL,OFF", &s) && s.mode[kRed] == kOff && !s.fire);  // the 2024 sketch's "all off"
  CHECK(parse("OFF", &s) && s.mode[kGreen] == kOff);
  CHECK(parse("RED;OFF;GREEN", &s) && s.mode[kRed] == kOff && s.mode[kGreen] == kOn);  // OFF resets
  CHECK(parse("FIRE", &s) && s.fire);
  CHECK(parse("ALL,FIRE", &s) == false);  // FIRE is a name, not a mode
  CHECK(parse("GREEN;", &s) && s.mode[kGreen] == kOn);

  // Errors leave the previous state alone.
  State before;
  parse("BLUE,SLOW", &before);
  s = before;
  char err[64];
  CHECK(!parse_command("PURPLE", 6, &s, err, sizeof err) && strstr(err, "PURPLE"));
  CHECK(!parse_command("RED,BLINK", 9, &s, err, sizeof err) && strstr(err, "BLINK"));
  CHECK(!parse_command("", 0, &s, err, sizeof err));
  CHECK(!parse_command(";;", 2, &s, err, sizeof err));
  CHECK(!parse_command("OFF,ON", 6, &s, err, sizeof err));
  CHECK(memcmp(&s, &before, sizeof s) == 0);

  desc_is("GREEN", "GREEN,ON");
  desc_is("OFF", "OFF");
  desc_is("YELLOW,SLOW;ALARM,FAST", "YELLOW,SLOW;ALARM,FAST");
  desc_is("RED,FAST;GREEN,SLOW", "RED,FAST;GREEN,SLOW");
  desc_is("WHITE", "WHITE,ON");
  desc_is("CYAN", "GREEN,ON;BLUE,ON");
  desc_is("FIRE", "FIRE");
}

static void test_blink() {
  Timing t = {350, 150, 750, 250};
  State s;
  bool on[kChannels];
  parse("RED,FAST;GREEN,SLOW", &s);
  lit(s, t, 0, on);
  CHECK(on[kRed] && on[kGreen]);
  lit(s, t, 349, on);
  CHECK(on[kRed]);
  lit(s, t, 350, on);
  CHECK(!on[kRed]);
  lit(s, t, 500, on);
  CHECK(on[kRed]);  // fast period 500 ms
  lit(s, t, 749, on);
  CHECK(on[kGreen]);
  lit(s, t, 750, on);
  CHECK(!on[kGreen]);
  lit(s, t, 1000, on);
  CHECK(on[kGreen]);  // slow period 1000 ms
  parse("YELLOW,SLOW", &s);
  for (uint32_t ms = 0; ms < 3000; ms += 37) {
    lit(s, t, ms, on);
    CHECK(on[kRed] == on[kGreen]);  // the two halves of yellow stay in step
  }
  parse("FIRE", &s);
  lit(s, t, 0, on);
  CHECK(on[kRed] && !on[kGreen] && on[kAlarm]);
  lit(s, t, 1000, on);
  CHECK(on[kRed] && on[kGreen]);
}

static bool line(Settings* s, const char* text) {
  char err[96];
  bool ok = apply_line(s, text, err, sizeof err);
  if (!ok) printf("  (expected) %s -> %s\n", text, err);
  return ok;
}

static void test_settings() {
  Settings s;
  defaults(&s);
  CHECK(s.port == 1883 && s.dhcp && s.pin[kRed] == kNoPin && !s.allow_reset);
  char err[96];
  CHECK(!mqtt_ready(s, err, sizeof err) && strstr(err, "broker"));

  CHECK(line(&s, "broker = 192.168.1.10"));
  CHECK(line(&s, "# a comment"));
  CHECK(line(&s, "   "));
  CHECK(line(&s, "project=stacklight"));
  CHECK(line(&s, "client=acme"));
  CHECK(line(&s, "site=main-plant"));
  CHECK(line(&s, "role=cc-01   # trailing comment"));
  CHECK(line(&s, "asset=cc-0001\r"));
  CHECK(line(&s, "red=IO4"));
  CHECK(line(&s, "green=io5"));
  CHECK(line(&s, "blue=none"));
  CHECK(line(&s, "button=DI6"));
  CHECK(line(&s, "slow_on=600"));
  CHECK(line(&s, "allow_reset=true"));
  CHECK(line(&s, "password=a#b"));  // '#' only starts a comment after a space
  CHECK(strcmp(s.password, "a#b") == 0);
  CHECK(strcmp(s.role, "cc-01") == 0 && strcmp(s.asset, "cc-0001") == 0);
  CHECK(s.pin[kRed] == kIO4 && s.pin[kGreen] == kIO5 && s.button == kDI6 && s.timing.slow_on == 600);
  CHECK(mqtt_ready(s, err, sizeof err));
  CHECK(pins_ok(s, err, sizeof err));
  char t[160];
  CHECK(topic(s, "command", t, sizeof t) && strcmp(t, "stacklight/acme/main-plant/cc-01/command") == 0);

  CHECK(line(&s, "ip=192.168.1.50") && !s.dhcp && s.ip[3] == 50);
  CHECK(line(&s, "ip=dhcp") && s.dhcp);

  // Bad values are rejected and leave the old value.
  CHECK(!line(&s, "red=DI6"));  // inputs can't drive the light
  CHECK(!line(&s, "red=IO9"));
  CHECK(s.pin[kRed] == kIO4);
  CHECK(!line(&s, "port=70000"));
  CHECK(!line(&s, "port=abc"));
  CHECK(!line(&s, "ip=10.0.0"));
  CHECK(!line(&s, "fast_on=0"));
  CHECK(!line(&s, "colour=red"));
  CHECK(!line(&s, "no equals sign"));
  CHECK(!line(&s, "site=a-site-name-that-is-far-too-long-to-fit"));
  CHECK(strcmp(s.site, "main-plant") == 0);

  CHECK(line(&s, "alarm=IO4"));  // same pin as red
  CHECK(!pins_ok(s, err, sizeof err) && strstr(err, "IO4"));
}

static void test_levels() {
  // Levels are no longer settings: they come with each command. Old keys are refused with a hint.
  Settings s;
  defaults(&s);
  char err[160];
  for (const char* old : {"green_level=35", "red_level=100", "strip_green_level=50"}) {
    CHECK(!apply_line(&s, old, err, sizeof err) && strstr(err, "no longer used") && strstr(err, "IO5=26"));
  }

  uint16_t v;
  CHECK(parse_level("35", &v) && v == 350);
  CHECK(parse_level("27.5", &v) && v == 275);
  CHECK(parse_level("0", &v) && v == 0);
  CHECK(parse_level("100.0", &v) && v == 1000);
  CHECK(!parse_level("101", &v));
  CHECK(!parse_level("100.5", &v));
  CHECK(!parse_level("27.55", &v));  // one decimal at most
  CHECK(!parse_level("27.", &v));
  CHECK(!parse_level(".5", &v));
  CHECK(!parse_level("-5", &v));
  CHECK(!parse_level("half", &v));

  char text[8];
  format_level(275, text, sizeof text);
  CHECK(strcmp(text, "27.5") == 0);
  format_level(250, text, sizeof text);
  CHECK(strcmp(text, "25") == 0);
  format_level(1000, text, sizeof text);
  CHECK(strcmp(text, "100") == 0);
  format_level(5, text, sizeof text);
  CHECK(strcmp(text, "0.5") == 0);

  CHECK(level_duty(0) == 0);
  CHECK(level_duty(1000) == 255);
  CHECK(level_duty(2000) == 255);
  CHECK(level_duty(500) == 128);
  CHECK(level_duty(270) == 69 && level_duty(275) == 70 && level_duty(280) == 71);  // 27.5 % is its own step
}

// IO and STRIP items: brightness per output and per pixel.
static void test_brightness_commands() {
  static State s;
  CHECK(parse("IO5=26", &s) && s.io_set[5] && s.io[5].level == 260 && s.io[5].mode == kOn && !s.strip_set);
  CHECK(parse("io4 = 100 , slow", &s) && s.io[4].level == 1000 && s.io[4].mode == kSlow);
  CHECK(parse("IO0=27.5,FAST", &s) && s.io[0].level == 275 && s.io[0].mode == kFast && !s.io_set[1]);
  CHECK(parse("IO5=40,OFF", &s) && s.io_set[5] && s.io[5].level == 0 && s.io[5].mode == kOn);  // off is level 0
  CHECK(parse("GREEN;IO5=26", &s) && s.mode[kGreen] == kOn && s.io[5].level == 260);  // names and pins together

  CHECK(parse("STRIP=100,40,0", &s) && s.strip_set);
  CHECK(s.pixel[0][0] == 1000 && s.pixel[0][1] == 400 && s.pixel[0][2] == 0 && s.pixel[0][3] == 0);
  CHECK(s.pixel[kLightMaxPixels - 1][1] == 400 && s.pixel_mode[17] == kOn);
  CHECK(parse("STRIP=0,0,0,0,30;STRIP[0-9]=100,0,0,0,0,FAST;STRIP[49]=0,0,100", &s));
  CHECK(s.pixel[0][0] == 1000 && s.pixel_mode[0] == kFast && s.pixel[9][0] == 1000 && s.pixel[9][4] == 0);
  CHECK(s.pixel[10][0] == 0 && s.pixel[10][4] == 300 && s.pixel_mode[10] == kOn);
  CHECK(s.pixel[49][2] == 1000 && s.pixel[49][4] == 0 && s.pixel[50][4] == 300);
  CHECK(parse("STRIP[3]=0,0,0,0,0,SLOW", &s) && s.pixel_mode[3] == kOn);  // a dark pixel is dark in any mode
  CHECK(parse("STRIP=10,20,30;OFF", &s) && !s.strip_set);  // OFF clears pixels too

  // Errors, each leaving the state alone.
  static State before;
  parse("BLUE,SLOW;IO5=26", &before);
  s = before;
  char err[96];
  const char* bad[] = {"IO6=50",        "IO=50",           "IOX=50",         "IO5=",          "IO5=101",
                       "IO5=50,60",     "IO5=50,BLINK",    "IO5=SLOW,50",    "STRIP=1,2",     "STRIP=1,2,3,4",
                       "STRIP=1,2,3,4,5,6", "STRIP[300]=1,2,3", "STRIP[5-2]=1,2,3", "STRIP[1-]=1,2,3",
                       "STRIP[2]x=1,2,3", "STRIPE=1,2,3",  "PIXEL=1,2,3",    "STRIP=1,2,3,FAST,ON"};
  for (const char* b : bad) {
    bool rejected = !parse_command(b, strlen(b), &s, err, sizeof err);
    if (!rejected) fprintf(stderr, "accepted bad command %s\n", b);
    CHECK(rejected);
  }
  CHECK(memcmp(&s, &before, sizeof s) == 0);

  // Descriptions: canonical, and they parse back to the same state.
  desc_is("IO5=26", "IO5=26");
  desc_is("io4=100,slow;io5=27.5", "IO4=100,SLOW;IO5=27.5");
  desc_is("GREEN;IO5=26", "GREEN,ON;IO5=26");
  desc_is("STRIP=100,40,0", "STRIP=100,40,0,0,0");
  desc_is("STRIP[0-9]=100,0,0,0,0,FAST", "STRIP[0-9]=100,0,0,0,0,FAST");
  desc_is("STRIP=0,0,0,0,30;STRIP[0-9]=100,0,0,0,0;STRIP[49]=0,0,100",
          "STRIP[0-9]=100,0,0,0,0;STRIP[10-48]=0,0,0,0,30;STRIP[49]=0,0,100,0,0;STRIP[50-299]=0,0,0,0,30");
  desc_is("STRIP=0,0,0", "STRIP=0,0,0,0,0");  // a dark strip still overrides the colour names
  desc_is("RED;STRIP[7]=0,100,0", "RED,ON;STRIP[7]=0,100,0,0,0");

  // PWM duty per IO pin: colour names light their pin at full, IO items override their pin.
  const Timing t = {350, 150, 750, 250};
  const int8_t pin[kChannels] = {kIO4, kIO5, kNoPin, kNoPin};
  uint8_t duty[kIoPins];
  parse("YELLOW", &s);
  io_duty(s, t, 0, pin, duty);
  CHECK(duty[4] == 255 && duty[5] == 255 && duty[0] == 0);
  parse("YELLOW;IO5=26", &s);
  io_duty(s, t, 0, pin, duty);
  CHECK(duty[4] == 255 && duty[5] == level_duty(260));
  parse("IO4=100,SLOW;IO5=0", &s);
  io_duty(s, t, 100, pin, duty);
  CHECK(duty[4] == 255 && duty[5] == 0);
  io_duty(s, t, 800, pin, duty);  // slow is off from 750 to 1000 ms
  CHECK(duty[4] == 0);
}

static void ini_is(const char* in, const char* want) {
  const char* const keys[2] = {"green_level", "red_level"};
  const char* const vals[2] = {"25", "100"};
  char out[512];
  long n = set_keys(in, strlen(in), keys, vals, 2, out, sizeof out);
  if (n < 0 || strcmp(out, want) != 0 || (size_t)n != strlen(want)) {
    fprintf(stderr, "set_keys(%s) = %s, want %s\n", in, n < 0 ? "(error)" : out, want);
    failures++;
  }
}

static void test_set_keys() {
  // Replaced in place, comments and other lines untouched, missing keys appended.
  ini_is("# c\nred=IO4\ngreen_level=100\nport=1883\n", "# c\nred=IO4\ngreen_level=25\nport=1883\nred_level=100\n");
  // Spacing around '=' and an inline comment: the whole line is rewritten.
  ini_is("  green_level = 40   # was 40\n", "green_level=25\nred_level=100\n");
  // Commented-out keys and keys that only start the same are not touched.
  ini_is("#green_level=10\ngreen_level_x=1\n", "#green_level=10\ngreen_level_x=1\ngreen_level=25\nred_level=100\n");
  // CRLF files stay CRLF; a last line without a newline gets one before the appended keys.
  ini_is("broker=x\r\ngreen_level=1\r\nsite=y", "broker=x\r\ngreen_level=25\r\nsite=y\r\nred_level=100\r\n");
  // Every line setting a key is replaced, so a later duplicate can't win.
  ini_is("green_level=1\ngreen_level=2\nred_level=3\n", "green_level=25\ngreen_level=25\nred_level=100\n");
  ini_is("", "green_level=25\nred_level=100\n");

  // A null value removes the key's lines.
  {
    const char* const keys[1] = {"green_level"};
    const char* const vals[1] = {nullptr};
    char out[128];
    const char* in = "red=IO4\ngreen_level=26\r\nport=1883\ngreen_level=30";
    CHECK(set_keys(in, strlen(in), keys, vals, 1, out, sizeof out) > 0 && strcmp(out, "red=IO4\nport=1883\n") == 0);
    CHECK(set_keys("port=1883\n", 10, keys, vals, 1, out, sizeof out) > 0 && strcmp(out, "port=1883\n") == 0);
  }

  // Too small an output buffer is an error, not a truncated file.
  const char* const keys[1] = {"strip_pixels"};
  const char* const vals[1] = {"25"};
  char small[8];
  CHECK(set_keys("port=1883\n", 10, keys, vals, 1, small, sizeof small) == -1);

  // The result parses: apply each line.
  const char* in = "red=IO4\ngreen=IO5\nstrip_pixels=100\n";
  char out[256];
  CHECK(set_keys(in, strlen(in), keys, vals, 1, out, sizeof out) > 0);
  Settings s;
  defaults(&s);
  char err[96];
  for (char* l = strtok(out, "\n"); l; l = strtok(nullptr, "\n")) CHECK(apply_line(&s, l, err, sizeof err));
  CHECK(s.strip_pixels == 25 && s.pin[kGreen] == kIO5);
}

// Decodes SPI bytes as a WS2805 would: each data bit starts with a high pulse; a long high is a '1'.
// Also measures every pulse (in SPI bit periods of 200 ns) and the trailing low (the reset).
struct Decoded {
  std::vector<uint8_t> bytes;
  int min_high0 = 1 << 30, max_high0 = 0, min_high1 = 1 << 30, max_high1 = 0;
  bool periods_ok = true;
  int reset_bits = 0;
  int lead_bits = 0;
};
static Decoded ws2805_decode(const uint8_t* spi, size_t len, int bits_per_bit) {
  std::vector<int> bits;
  for (size_t i = 0; i < len; i++)
    for (int b = 7; b >= 0; b--) bits.push_back((spi[i] >> b) & 1);
  Decoded d;
  std::vector<int> data;
  size_t i = 0;
  while (i < bits.size() && bits[i] == 0) i++;  // skip the lead-in (a long low reads as idle, not data)
  d.lead_bits = (int)i;
  while (i < bits.size()) {
    size_t h = i;
    while (h < bits.size() && bits[h] == 1) h++;
    size_t l = h;
    while (l < bits.size() && bits[l] == 0) l++;
    int high = (int)(h - i), low = (int)(l - h);
    if (high == 0) {  // only the trailing low is left
      d.reset_bits = low;
      break;
    }
    bool one = high * 2 >= bits_per_bit;
    data.push_back(one);
    if (one) d.min_high1 = std::min(d.min_high1, high), d.max_high1 = std::max(d.max_high1, high);
    else d.min_high0 = std::min(d.min_high0, high), d.max_high0 = std::max(d.max_high0, high);
    if (l == bits.size()) {  // the last bit's low runs into the reset
      d.reset_bits = low - (bits_per_bit - high);
      break;
    }
    if (high + low != bits_per_bit) d.periods_ok = false;
    i = l;
  }
  for (size_t k = 0; k + 7 < data.size(); k += 8) {
    uint8_t v = 0;
    for (int j = 0; j < 8; j++) v = (uint8_t)((v << 1) | data[k + j]);
    d.bytes.push_back(v);
  }
  return d;
}

static void test_strip() {
  // Encoding: for every timing, what a WS2805 decodes is exactly the colour, for every pixel.
  const uint8_t color[kStripChannels] = {0xA5, 0x00, 0xFF, 0x01, 0x80};
  const int pixels = 4;
  // Expected pulses per timing, in SPI bits: high of a '0', high of a '1'.
  const int expect_h0[kStripTimings] = {2, 1, 1, 1, 4, 3}, expect_h1[kStripTimings] = {4, 3, 2, 4, 9, 6};
  for (int ti = 0; ti < kStripTimings; ti++) {
    const StripTiming& t = strip_timing(ti);
    std::vector<uint8_t> spi(strip_frame_bytes(pixels, t), 0xEE);
    CHECK(spi.size() == kStripLeadBytes + (size_t)pixels * kStripChannels * t.bits + strip_reset_bytes(t));
    strip_encode_solid(color, pixels, t, spi.data());
    Decoded d = ws2805_decode(spi.data(), spi.size(), t.bits);
    CHECK(d.bytes.size() == (size_t)pixels * kStripChannels);
    for (size_t k = 0; k < d.bytes.size(); k++) CHECK(d.bytes[k] == color[k % kStripChannels]);
    CHECK(d.periods_ok);
    CHECK(d.min_high0 == expect_h0[ti] && d.max_high0 == expect_h0[ti]);
    CHECK(d.min_high1 == expect_h1[ti] && d.max_high1 == expect_h1[ti]);
    double bit_ns = 1e9 / t.spi_hz;
    CHECK(d.reset_bits * bit_ns >= 280000);  // reset >= 280 us
    CHECK(d.lead_bits == (int)kStripLeadBytes * 8);  // low lead-in, then the first pixel's first bit
    CHECK(spi[kStripLeadBytes] & 0x80);
    int ns[4];
    strip_pulses(t, ns);
    CHECK(abs(ns[0] - (int)(expect_h0[ti] * bit_ns + 0.5)) <= 1 && abs(ns[2] - (int)(expect_h1[ti] * bit_ns + 0.5)) <= 1);
    CHECK(abs(ns[0] + ns[1] - (int)(t.bits * bit_ns + 0.5)) <= 1 && ns[2] + ns[3] == ns[0] + ns[1]);
    CHECK(t.bits <= kStripMaxBits);
  }
  // Raw test patterns: any byte count per pixel decodes back exactly; too big for the buffer is refused.
  {
    const uint8_t raw[6] = {0x00, 0x00, 0x00, 0xFF, 0xFF, 0x5A};
    const StripTiming& t = strip_timing(4);
    std::vector<uint8_t> buf(4096);
    size_t len = strip_encode_raw(raw, 6, 3, t, buf.data(), buf.size());
    CHECK(len == kStripLeadBytes + 3 * 6 * t.bits + strip_reset_bytes(t));
    Decoded d = ws2805_decode(buf.data(), len, t.bits);
    CHECK(d.bytes.size() == 18);
    for (size_t k = 0; k < d.bytes.size(); k++) CHECK(d.bytes[k] == raw[k % 6]);
    CHECK(strip_encode_raw(raw, 6, 3, t, buf.data(), 100) == 0);
    CHECK(strip_encode_raw(raw, 0, 3, t, buf.data(), buf.size()) == 0);
    CHECK(strip_encode_raw(raw, 9, 3, t, buf.data(), buf.size()) == 0);
  }
  // Timing 0 against the WS2805 datasheet: T0H 400 ns (20 ns over 380, see Strip.h), T1H 800, T0L 1000,
  // T1L 600, period 1.4 us (>= 1.25).
  int ns[4];
  strip_pulses(strip_timing(0), ns);
  CHECK(ns[0] == 400 && ns[1] == 1000 && ns[2] == 800 && ns[3] == 600);
  CHECK(&strip_timing(-1) == &strip_timing(0) && &strip_timing(9) == &strip_timing(0));
  // Timing 4, the NeoPixelBus-like one: 333/750 ns and 750/333 ns, 1.083 us per bit, on the 48 MHz clock.
  strip_pulses(strip_timing(4), ns);
  CHECK(ns[0] == 333 && ns[1] == 750 && ns[2] == 750 && ns[3] == 333);
  CHECK(strip_timing(4).fast_clock && 48000000 / (2 * strip_timing(4).spi_hz) - 1 == 1);  // BAUD 1
  CHECK(strip_timing(5).fast_clock && 48000000 / (2 * strip_timing(5).spi_hz) - 1 == 2);  // BAUD 2
  CHECK(strip_frame_bytes(0, strip_timing(0)) == kStripLeadBytes + strip_reset_bytes(strip_timing(0)));
  CHECK(strip_frame_bytes(1000, strip_timing(0)) == strip_frame_bytes(kStripMaxPixels, strip_timing(0)));
  CHECK(strip_frame_bytes(kStripMaxPixels, strip_timing(0)) <= kStripMaxFrameBytes);

  // Rendering: the colour names on every pixel at full brightness, unless STRIP items paint the positions.
  {
    static State st;
    static StripEffects fx;
    static Layout line, fold;
    char lerr[96];
    CHECK(layout_parse("line", 50, &line, lerr, sizeof lerr) && line.positions == 50 && !line.wrap);
    CHECK(layout_parse("fold", 50, &fold, lerr, sizeof lerr) && fold.positions == 25);
    const Timing t = {350, 150, 750, 250};
    const uint8_t rgb[3] = {0, 1, 2}, grb[3] = {1, 0, 2};
    uint8_t px[50 * kStripChannels];
    auto pix = [&](int i) { return px + i * kStripChannels; };
    strip_effects_reset(&fx, 1);

    parse("YELLOW;ALARM", &st);
    strip_render(st, t, 0, line, rgb, &fx, 50, px);
    CHECK(pix(5)[0] == 255 && pix(5)[1] == 255 && pix(5)[2] == 0 && pix(5)[3] == 0 && pix(5)[4] == 0);
    parse("GREEN", &st);
    strip_render(st, t, 0, line, grb, &fx, 50, px);
    CHECK(pix(5)[0] == 255 && pix(5)[1] == 0 && pix(5)[2] == 0);  // G R B strips: green goes first
    parse("STRIP=100,40,0,10,20;STRIP[3]=0,0,100,0,0,SLOW", &st);
    strip_render(st, t, 0, line, grb, &fx, 50, px);
    CHECK(pix(5)[0] == level_duty(400) && pix(5)[1] == 255 && pix(5)[3] == level_duty(100) && pix(5)[4] == level_duty(200));
    CHECK(pix(3)[2] == 255);
    strip_render(st, t, 800, line, grb, &fx, 50, px);  // slow blink is off from 750 to 1000 ms
    CHECK(pix(3)[2] == 0);
    parse("RED;STRIP[0]=0,100,0", &st);  // with a STRIP item, unpainted positions are dark, not red
    strip_render(st, t, 0, line, rgb, &fx, 50, px);
    CHECK(pix(1)[0] == 0 && pix(1)[1] == 0 && pix(1)[2] == 0 && pix(0)[1] == 255);
    // Warm white with status pixels at the ends.
    parse("IO5=26;STRIP=0,0,0,100,0;STRIP[0]=0,100,0;STRIP[49]=0,100,0", &st);
    strip_render(st, t, 0, line, rgb, &fx, 50, px);
    CHECK(pix(0)[1] == 255 && pix(0)[3] == 0 && pix(49)[1] == 255 && pix(25)[3] == 255 && pix(25)[1] == 0);

    // Folded: both legs show the same position side by side.
    parse("STRIP[0]=100,0,0;STRIP[24]=0,0,100", &st);
    strip_render(st, t, 0, fold, rgb, &fx, 50, px);
    CHECK(pix(0)[0] == 255 && pix(49)[0] == 255 && pix(24)[2] == 255 && pix(25)[2] == 255 && pix(10)[0] == 0);

    // SPARKLE flashes physical pixels, random along the whole strand rather than mirrored on both legs, and
    // leaves the pixels of later items (a status pixel) alone.
    parse("STRIP=SPARKLE,0/0/0/0/40,0/0/0/3/0;STRIP[12]=0,5,0", &st);
    strip_effects_reset(&fx, 3);
    int mirrored = 0, flashes = 0, legs[2] = {0, 0};
    for (uint32_t ms = 0; ms <= 20000; ms += 40) {
      strip_render(st, t, ms, fold, rgb, &fx, 50, px);
      CHECK(pix(12)[1] == level_duty(50) && pix(37)[1] == level_duty(50) && pix(12)[4] == 0 && pix(37)[4] == 0);
      for (int i = 0; i < 50; i++) {
        if (pix(i)[4] != 102) {
          CHECK(i == 12 || i == 37 || (pix(i)[3] == 8 && pix(i)[4] == 0));
          continue;
        }
        flashes++;
        legs[i >= 25]++;
        mirrored += pix(49 - i)[4] == 102;
      }
    }
    CHECK(flashes >= 480 && flashes <= 520);  // 25 a second for 20 s
    CHECK(legs[0] > 150 && legs[1] > 150);    // both legs, independently
    CHECK(mirrored < 10);                     // not in pairs

    // Layout maps.
    static Layout L;
    CHECK(layout_parse("0-24|49-25", 50, &L, lerr, sizeof lerr) && L.positions == 25 && L.pos[49] == 0 && L.pos[25] == 24);
    CHECK(layout_parse("24-0,25-49", 50, &L, lerr, sizeof lerr) && L.positions == 50 && L.pos[24] == 0 && L.pos[0] == 24 && L.pos[25] == 25);
    CHECK(layout_parse("0-16|33-17|34-49", 50, &L, lerr, sizeof lerr) && L.positions == 17 && L.pos[33] == 0 && L.pos[34] == 0 && L.pos[49] == 15);
    CHECK(layout_parse("0-9", 50, &L, lerr, sizeof lerr) && L.positions == 10 && L.pos[10] == -1);  // the rest dark
    CHECK(layout_parse("RING", 50, &L, lerr, sizeof lerr) && L.wrap && L.positions == 50);
    CHECK(!layout_parse("0-50", 50, &L, lerr, sizeof lerr) && strstr(lerr, "past"));
    CHECK(!layout_parse("0-9,5-12", 50, &L, lerr, sizeof lerr) && strstr(lerr, "twice"));
    CHECK(!layout_parse("zigzag", 50, &L, lerr, sizeof lerr));
    CHECK(!layout_parse("0-9;10-20", 50, &L, lerr, sizeof lerr));
    CHECK(!layout_parse("0-", 50, &L, lerr, sizeof lerr));

    // A frame from per-pixel bytes decodes back to those bytes.
    uint8_t bytes[3 * kStripChannels] = {1, 2, 3, 4, 5, 0x80, 0x40, 0x01, 0xFF, 0x00, 9, 8, 7, 6, 5};
    std::vector<uint8_t> spi(strip_frame_bytes(3, strip_timing(4)));
    strip_encode(bytes, 3, strip_timing(4), spi.data());
    Decoded d = ws2805_decode(spi.data(), spi.size(), strip_timing(4).bits);
    CHECK(d.bytes.size() == sizeof bytes && memcmp(d.bytes.data(), bytes, sizeof bytes) == 0);
    CHECK(d.lead_bits == (int)kStripLeadBytes * 8);
  }

  // Settings.
  Settings s;
  defaults(&s);
  char err[96];
  CHECK(s.strip_port == kNoStrip && s.strip_pixels == 0);
  CHECK(!strip_ready(s, err, sizeof err) && err[0] == '\0');  // not configured: no complaint
  CHECK(line(&s, "strip_pixels=50"));
  CHECK(!strip_ready(s, err, sizeof err) && strstr(err, "strip"));
  CHECK(line(&s, "strip=com0") && s.strip_port == 0);
  CHECK(strip_ready(s, err, sizeof err));
  CHECK(line(&s, "strip=COM1") && s.strip_port == 1);
  CHECK(line(&s, "strip=none") && s.strip_port == kNoStrip);
  CHECK(!line(&s, "strip=COM2"));
  CHECK(!line(&s, "strip_pixels=0"));
  CHECK(!line(&s, "strip_pixels=301"));
  CHECK(s.strip_timing == 4 && line(&s, "strip_timing=2") && s.strip_timing == 2);
  CHECK(s.strip_order[0] == 0 && s.strip_order[1] == 1 && s.strip_order[2] == 2);
  CHECK(line(&s, "strip_order=grb") && s.strip_order[0] == 1 && s.strip_order[1] == 0 && s.strip_order[2] == 2);
  CHECK(!line(&s, "strip_order=RRB"));
  CHECK(!line(&s, "strip_order=RGBW"));
  CHECK(!line(&s, "strip_order=RGX"));
  CHECK(s.strip_order[0] == 1);
  CHECK(line(&s, "strip_timing=5") && s.strip_timing == 5);
  CHECK(!strcmp(s.strip_layout, "line") && line(&s, "strip_layout=0-24|49-25") && !strcmp(s.strip_layout, "0-24|49-25"));
  CHECK(line(&s, "strip_layout=fold") && !line(&s, "strip_layout=zigzag") && !strcmp(s.strip_layout, "fold"));
  char err2[160];
  CHECK(!apply_line(&s, "strip_mirror=true", err2, sizeof err2) && strstr(err2, "strip_layout=fold"));
  CHECK(!line(&s, "strip_timing=6"));
}

// Effects: every one parses, renders in range, and does something over time; named colours and speeds work.
static void test_effects() {
  static State st;
  static EffectState es;
  static uint8_t out[60][kEffectChannels];
  char err[96];
  for (int id = 1; id < kEffectCount; id++) {
    const char* name = effect_name((EffectId)id);
    CHECK(effect_by_name(name) == (EffectId)id);
    char cmd[64];
    snprintf(cmd, sizeof cmd, "STRIP[0-29]=%s,FAST", name);
    bool ok = parse_command(cmd, strlen(cmd), &st, err, sizeof err);
    if (!ok) fprintf(stderr, "%s: %s\n", cmd, err);
    CHECK(ok && st.fx_count == 1 && st.fx[0].id == id && st.fx[0].speed == 2 && st.pixel_fx[29] == 1 && st.pixel_fx[30] == 0);
    effect_reset(&es, 99);
    long lit = 0, changed = 0;
    uint8_t prev[60][kEffectChannels] = {};
    for (uint32_t ms = 0; ms <= 12000; ms += 40) {  // 12 s: long enough for lightning and meteors to appear
      effect_render(st.fx[0], &es, 30, false, ms, out);
      for (int p = 0; p < 30; p++)
        for (int c = 0; c < kEffectChannels; c++) {
          lit += out[p][c] > 0;
          changed += out[p][c] != prev[p][c];
        }
      memcpy(prev, out, sizeof prev);
    }
    if (!lit || !changed) fprintf(stderr, "effect %s: lit %ld, changed %ld\n", name, lit, changed);
    CHECK(lit > 0);
    CHECK(changed > 0);
  }
  {
    // BULBS: no step anywhere in the bulbs (every colour channel moves at most 12 of 255 per 20 ms frame, the
    // snowflake aside), and over 30 s every bulb shows several colours while its two positions stay the same colour.
    CHECK(parse_command("STRIP[0-40]=BULBS", 17, &st, err, sizeof err) && st.fx[0].id == kBulbsFx);
    effect_reset(&es, 1);
    uint8_t prev[60][kEffectChannels] = {};
    int worst = 0, colours = 0;
    uint8_t seen[41] = {};
    int same_as_next = 0, compared = 0;
    for (uint32_t ms = 0; ms <= 30000; ms += 20) {
      effect_render(st.fx[0], &es, 41, false, ms, out);
      for (int p = 0; p < 41; p++) {
        const bool spark = out[p][3] || prev[p][3];
        for (int c = 0; c < 3; c++) {
          if (ms && !spark) worst = abs(out[p][c] - prev[p][c]) > worst ? abs(out[p][c] - prev[p][c]) : worst;
        }
        if (out[p][0] == 0 && out[p][1] == 0 && out[p][2] == 255) seen[p] |= 1;  // blue
        if (out[p][0] == 255 && out[p][1] == 0 && out[p][2] == 0) seen[p] |= 2;   // red
        if (ms < 7000 && p + 1 < 41) {  // before the first flake
          compared++;
          same_as_next += !memcmp(out[p], out[p + 1], 3);
        }
      }
      memcpy(prev, out, sizeof prev);
    }
    for (int b = 0; b < 41; b++) colours += seen[b] == 3;
    if (worst > 12 || colours < 41 || same_as_next * 5 > compared)
      fprintf(stderr, "BULBS: worst step %d, bulbs seen red and blue %d, same as the next %d of %d\n", worst, colours,
              same_as_next, compared);
    CHECK(worst <= 12);
    CHECK(colours == 41);
    CHECK(same_as_next * 5 <= compared);  // one-pixel bulbs: neighbours mostly differ
  }
  {
    // BULBS draws no sparks: over 60 s at 2 ms frames, both whites never reach 255 (the flake peaks at 150).
    CHECK(parse_command("PIX[0-40]=BULBS,8", 17, &st, err, sizeof err) && st.fx[0].id == kBulbsFx && st.fx[0].level == 80);
    effect_reset(&es, 7);
    int sparks = 0, bright = 0;
    for (uint32_t ms = 5000; ms < 65000; ms += 2) {
      effect_render(st.fx[0], &es, 41, false, ms, out);
      for (int p = 0; p < 41; p++) {
        sparks += out[p][3] == 255 || out[p][4] == 255;
        if (!out[p][3] && !out[p][4])
          for (int c = 0; c < 3; c++) bright = out[p][c] > bright ? out[p][c] : bright;
      }
    }
    CHECK(sparks == 0);
    CHECK(bright > 0 && bright <= 21);  // 8 % of 255
  }
  {
    // BULBS snowflake, without geometry (position = index): the first one about kBulbFlakeFirstMs in, then more;
    // each falls from the last position to the first, never back up, faster as it goes (gravity).
    CHECK(parse_command("PIX[0-40]=BULBS,8", 17, &st, err, sizeof err));
    effect_reset(&es, 3);
    int flakes = 0, last_head = -1, first_seen = -1, at_top = -1, at_mid = -1, at_bottom = -1;
    bool moving_up = false;
    for (uint32_t ms = 1000; ms < 200000; ms += 10) {
      effect_render(st.fx[0], &es, 41, false, ms, out);
      int head = -1, best = 0;
      for (int p = 0; p < 41; p++)
        if (out[p][4] > best && out[p][4] < 255) best = out[p][4], head = p;  // brightest cool white, not a spark
      if (best < 60) head = -1;
      if (head >= 0 && last_head < 0) {
        flakes++;
        if (first_seen < 0) first_seen = (int)ms;
      }
      if (flakes == 1 && head == 39 && at_top < 0) at_top = (int)ms;
      if (flakes == 1 && head == 20 && at_mid < 0) at_mid = (int)ms;
      if (flakes == 1 && head == 1 && at_bottom < 0) at_bottom = (int)ms;
      if (head >= 0 && last_head >= 0 && head > last_head) moving_up = true;
      last_head = head;
    }
    if (flakes < 3 || moving_up || !(at_mid - at_top > 2 * (at_bottom - at_mid) / 3))
      fprintf(stderr, "BULBS flakes %d, first at %d ms, moving up %d, top %d mid %d bottom %d\n", flakes, first_seen,
              moving_up, at_top, at_mid, at_bottom);
    CHECK(flakes >= 3 && flakes <= 7);  // 200 s: one at ~9 s, then every 30..60 s
    CHECK(first_seen >= 9000 && first_seen < 10000);
    CHECK(!moving_up);
    CHECK(at_top > 0 && at_mid > at_top && at_bottom > at_mid);
    CHECK(at_mid - at_top > at_bottom - at_mid);  // the top half takes longer: it accelerates
  }
  {
    // BULBS snowflake on a folded strip's layout (two legs side by side, 0-19 and 38-20, and a stub 39-40): one smooth
    // pixel falling straight down one leg toward position 0, never on the stub, at most two pixels lit (adjacent,
    // their light summing to the flake's), and every position it passes turns a random colour for kBulbTintMs.
    static Layout L;
    CHECK(layout_parse("0-19|38-20|39-40", 41, &L, err, sizeof err));
    CHECK(L.leg[0] == 0 && L.leg[19] == 0 && L.leg[20] == 1 && L.leg[38] == 1 && L.leg[39] == 2 && L.pos[38] == 0);
    CHECK(parse_command("PIX[0-40]=BULBS,8", 17, &st, err, sizeof err));
    for (uint32_t seed : {5u, 6u, 11u, 12u}) {
      effect_reset(&es, seed);
      int leg_seen = -1, two_legs = 0, wide = 0, apart = 0, stub = 0, uneven = 0, frames = 0;
      int tinted_after = -1, tinted_later = -1;
      float last_height = 99;
      bool rising = false;
      uint32_t ended = 0;
      for (uint32_t ms = 1000; ms < 16000; ms += 10) {
        effect_render(st.fx[0], &es, 41, false, ms, out, L.pos, L.leg);
        int lit = 0, first = -1, last = -1, sum = 0;
        float height = 0;
        for (int p = 0; p < 41; p++) {
          if (!out[p][4]) continue;
          if (L.leg[p] == 2) stub++;
          if (leg_seen < 0) leg_seen = L.leg[p];
          if (L.leg[p] != leg_seen) two_legs++;
          lit++;
          sum += out[p][4];
          height += L.pos[p] * out[p][4];
          if (first < 0) first = L.pos[p];
          last = L.pos[p];
        }
        if (lit) {
          frames++;
          wide += lit > 2;
          apart += lit == 2 && abs(first - last) != 1;
          uneven += lit == 2 && (sum < 147 || sum > 152);  // shared light adds up to the flake's 150
          height /= (float)sum;
          if (height > last_height + 0.01f) rising = true;
          last_height = height;
        } else if (frames && !ended) {
          ended = ms;
          tinted_after = 0;
          for (int p = 0; p < 41; p++) tinted_after += es.t[p] != 0;
        }
        if (ended && ms == ended + 2000) {
          tinted_later = 0;
          for (int p = 0; p < 41; p++) tinted_later += es.t[p] != 0;
        }
      }
      if (!frames || rising || stub || two_legs || wide || apart || uneven || tinted_after < 15 || tinted_later != 0)
        fprintf(stderr, "BULBS snow (seed %u): frames %d rising %d stub %d two legs %d wide %d apart %d uneven %d, "
                "tinted %d then %d\n", seed, frames, rising, stub, two_legs, wide, apart, uneven, tinted_after,
                tinted_later);
      CHECK(frames > 0);
      CHECK(!rising);
      CHECK(stub == 0 && two_legs == 0);  // straight down one leg
      CHECK(wide == 0 && apart == 0 && uneven == 0);  // one smooth pixel
      CHECK(tinted_after >= 15);  // a trail of random colours the length of the leg
      CHECK(tinted_later == 0);   // faded back into the bulbs
    }
  }
  {
    // The network pixel: red without a link, amber without an address, amber blinking without a broker, green when
    // connected with a short amber flash per MQTT message; it lands in wire order; net_pixel parses and validates.
    uint8_t c[kStripChannels];
    net_pixel_color(kNetOff, 0, 0, false, c);
    CHECK(c[0] == 0 && c[1] == 0 && c[2] == 0);
    net_pixel_color(kNetNoLink, 0, 0, false, c);
    CHECK(c[0] > 0 && c[1] == 0 && c[2] == 0);
    net_pixel_color(kNetNoIp, 1500, 0, false, c);
    CHECK(c[0] > c[1] && c[1] > 0);
    net_pixel_color(kNetNoBroker, 500, 0, false, c);
    CHECK(c[0] > 0);
    net_pixel_color(kNetNoBroker, 1500, 0, false, c);
    CHECK(c[0] == 0 && c[1] == 0);
    net_pixel_color(kNetConnected, 5000, 0, false, c);
    CHECK(c[0] == 0 && c[1] > 0);
    net_pixel_color(kNetConnected, 5000, 4980, true, c);  // 20 ms after a message
    CHECK(c[0] > c[1] && c[0] >= 30);
    net_pixel_color(kNetConnected, 5000 + kNetFlashMs, 5000, true, c);
    CHECK(c[0] == 0 && c[1] > 0);
    uint8_t frame[3 * kStripChannels] = {};
    const uint8_t grb[3] = {1, 0, 2}, green[kStripChannels] = {0, 10, 0, 0, 0};
    strip_put_pixel(frame, 1, green, grb);
    CHECK(frame[5] == 10 && frame[6] == 0 && frame[0] == 0 && frame[10] == 0);
    static Settings s;
    defaults(&s);
    CHECK(s.net_pixel == -1);
    CHECK(apply_line(&s, "net_pixel=39", err, sizeof err) && s.net_pixel == 39);
    CHECK(apply_line(&s, "net_pixel=none", err, sizeof err) && s.net_pixel == -1);
    CHECK(!apply_line(&s, "net_pixel=300", err, sizeof err));
    CHECK(!apply_line(&s, "net_pixel=x", err, sizeof err));
  }
  // Colours and speeds; describe round-trips.
  CHECK(parse_command("STRIP=LASER,GREEN", 17, &st, err, sizeof err) && st.fx[0].ncolors == 1 && st.fx[0].color[0][1] == 1000);
  const char* two = "STRIP[0-9]=TWINKLE,SLOW,WARM,0/0/10";
  CHECK(parse_command(two, strlen(two), &st, err, sizeof err) && st.fx[0].speed == 0 && st.fx[0].ncolors == 2 &&
        st.fx[0].color[0][3] == 1000 && st.fx[0].color[1][2] == 100);
  desc_is("STRIP=FIRE,FAST", "STRIP=FIRE,FAST");
  desc_is("strip[10-19]=fire", "STRIP[10-19]=FIRE");
  desc_is("STRIP[0-9]=LASER,FAST,GREEN", "STRIP[0-9]=LASER,FAST,0/100/0/0/0");
  desc_is("STRIP[0-11]=WATER;STRIP[12-24]=FIRE,SLOW", "STRIP[0-11]=WATER;STRIP[12-24]=FIRE,SLOW");
  desc_is("STRIP=0,0,0,0,20;STRIP[0-24]=FIRE", "STRIP[0-24]=FIRE;STRIP[25-299]=0,0,0,0,20");
  for (const char* bad : {"STRIP=FIRE,OFF", "STRIP=FIRE,HOT", "STRIP=LASER,1/2", "STRIP=LASER,RED,BLUE,GREEN",
                          "STRIP[0]=FIRE;STRIP[1]=FIRE;STRIP[2]=FIRE;STRIP[3]=FIRE;STRIP[4]=FIRE;STRIP[5]=FIRE;"
                          "STRIP[6]=FIRE;STRIP[7]=FIRE;STRIP[8]=FIRE"}) {
    CHECK(!parse_command(bad, strlen(bad), &st, err, sizeof err));
  }
  // Dimmer, colour temperature and rate options.
  const char* opts = "STRIP=LIGHT,3000K,20";
  CHECK(parse_command(opts, strlen(opts), &st, err, sizeof err) && st.fx[0].kelvin == 3000 && st.fx[0].level == 200);
  desc_is("STRIP=LIGHT,4000K,20", "STRIP=LIGHT,20,4000K");
  desc_is("STRIP=STROBE,FAST,25HZ", "STRIP=STROBE,FAST,25HZ");
  desc_is("STRIP[0-9]=FIRE,40", "STRIP[0-9]=FIRE,40");
  CHECK(!parse_command("STRIP=LIGHT,90000K", 18, &st, err, sizeof err));
  CHECK(!parse_command("STRIP=STROBE,99HZ", 17, &st, err, sizeof err));
  {
    // LIGHT at 3000 K is the warm LEDs only, at 6500 K the cool ones; the dimmer scales it.
    EffectSpec w;
    memset(&w, 0, sizeof w);
    w.id = kLightFx, w.speed = 1, w.level = 1000, w.kelvin = 3000;
    effect_reset(&es, 1);
    effect_render(w, &es, 3, false, 0, out);
    CHECK(out[1][3] == 255 && out[1][4] == 0 && out[1][0] == 0);
    w.kelvin = 6500;
    effect_render(w, &es, 3, false, 0, out);
    CHECK(out[1][3] == 0 && out[1][4] == 255);
    w.kelvin = 4750, w.level = 200;
    effect_render(w, &es, 3, false, 0, out);
    CHECK(out[1][3] > 20 && out[1][3] < 30 && out[1][4] > 20 && out[1][4] < 30);  // half each, at 20 %
    w.kelvin = 2400, w.level = 1000;
    effect_render(w, &es, 3, false, 0, out);
    CHECK(out[1][3] == 255 && out[1][0] > 0);  // below 3000 K some red warms it
    // BEACON (MUTCD 50-60 a minute, lit 1/2 to 2/3): at normal speed 55 a minute, lit 60 % of each cycle.
    w.id = kBeaconFx, w.kelvin = 0;
    int on = 0, total = 0;
    for (uint32_t ms = 0; ms < 60000; ms += 10, total++) {
      effect_render(w, &es, 3, false, ms, out);
      on += out[0][0] > 0;
    }
    CHECK(on * 100 / total >= 55 && on * 100 / total <= 65);
    // STROBE at 25 HZ: 25 flashes a second.
    w.id = kStrobeFx, w.hz = 25;
    int flashes = 0;
    bool was = false;
    for (uint32_t ms = 0; ms < 1000; ms++) {
      effect_render(w, &es, 1, false, ms, out);
      bool lit_now = out[0][3] > 0;
      flashes += lit_now && !was;
      was = lit_now;
    }
    CHECK(flashes >= 24 && flashes <= 26);
  }
  uint16_t c[kEffectChannels];
  CHECK(parse_effect_color("AMBER", c) && c[0] == 1000 && c[1] == 450);
  CHECK(parse_effect_color("10/20/30/40/50", c) && c[4] == 500);
  CHECK(!parse_effect_color("10/20", c) && !parse_effect_color("PLAID", c));
  // Fire's palette: ember red, orange, yellow with warm white, white hot with cool white; tint moves the hue.
  uint8_t f[kEffectChannels];
  fire_color(0, 0, f);
  CHECK(f[0] == 0 && f[1] == 0 && f[3] == 0);
  fire_color(60, 0, f);
  CHECK(f[0] > 60 && f[1] < 20 && f[3] == 0);
  fire_color(140, 0, f);
  CHECK(f[0] == 255 && f[1] > 35 && f[1] < 90);
  fire_color(230, 0, f);
  CHECK(f[1] > 150 && f[3] > 150);
  fire_color(255, 0, f);
  CHECK(f[3] == 255 && f[4] > 150);
  uint8_t gold[kEffectChannels], red[kEffectChannels];
  fire_color(140, 100, gold);
  fire_color(140, -100, red);
  CHECK(gold[1] > red[1] && gold[0] == red[0]);
}

// RAMP: IO pins and strip effects rise from one level to another, drop straight back, and stay in step.
static void test_ramp() {
  static State s;
  CHECK(parse("IO4=RAMP,50,100,1250MS", &s) && s.io_set[4] && s.io[4].wave == kWaveRamp && s.io[4].from == 500 &&
        s.io[4].level == 1000 && s.io[4].ms == 1250 && s.io[4].speed == 1);
  CHECK(parse("io5 = ramp , 40", &s) && s.io[5].wave == kWaveRamp && s.io[5].from == 0 && s.io[5].level == 400 &&
        s.io[5].ms == 0);
  CHECK(parse("IO5=RAMP,40,FAST", &s) && s.io[5].speed == 2);
  CHECK(parse("IO5=RAMP,40;IO5=40", &s) && s.io[5].wave == kSteady && s.io[5].level == 400);  // a later item wins
  CHECK(ramp_period(1, 0) == 2000 && ramp_period(0, 0) == 4000 && ramp_period(2, 0) == 1000);
  CHECK(ramp_period(2, 1250) == 1250);
  CHECK(ramp_level(20, 60, 1250, 0) == 20 && ramp_level(20, 60, 1250, 625) == 40);
  CHECK(ramp_level(20, 60, 1250, 1249) == 59 && ramp_level(20, 60, 1250, 1250) == 20);  // straight back down
  CHECK(ramp_level(20, 60, 1250, 2500 + 625) == 40 && ramp_level(100, 0, 1000, 500) == 50);

  // IO duty follows the ramp, 50 % .. 100 %.
  const int8_t pins[kChannels] = {4, 5, -1, -1};
  const Timing t = {250, 250, 1000, 1000};
  uint8_t duty[kIoPins];
  CHECK(parse("IO4=RAMP,50,100,1250MS", &s));
  io_duty(s, t, 0, pins, duty);
  CHECK(duty[4] == level_duty(500) && duty[5] == 0);
  io_duty(s, t, 625, pins, duty);
  CHECK(duty[4] == level_duty(750));
  io_duty(s, t, 1249, pins, duty);
  CHECK(duty[4] >= 254);
  io_duty(s, t, 1250, pins, duty);
  CHECK(duty[4] == level_duty(500));

  // The status-master DND command: the strip pixel ramps 2 % .. 6 % red in step with IO4.
  static EffectState es;
  uint8_t px[1][kEffectChannels];
  const char* dnd = "IO4=RAMP,50,100,1250MS;STRIP=0,0,0,3,0;STRIP[12]=RAMP,2/0/0,6/0/0,1250MS";
  CHECK(parse(dnd, &s) && s.fx_count == 1 && s.fx[0].id == kRampFx && s.fx[0].ms == 1250 && s.fx[0].ncolors == 2);
  CHECK(s.pixel_fx[12] == 1 && s.pixel_fx[11] == 0 && s.pixel[11][3] == 30);
  const struct { uint32_t ms; uint8_t red, io; } steps[] = {
      {0, 5, 128}, {625, 10, 191}, {1250, 5, 128}, {100000 + 625, 10, 191}};  // 2 % = 5.1, 4 % = 10.2 of 255
  for (const auto& st : steps) {
    effect_render(s.fx[0], &es, 1, false, st.ms, px);
    io_duty(s, t, st.ms, pins, duty);
    if (px[0][0] != st.red || duty[4] != st.io)
      fprintf(stderr, "ramp at %u ms: red %u (want %u), IO4 %u (want %u)\n", (unsigned)st.ms, px[0][0], st.red,
              duty[4], st.io);
    CHECK(px[0][0] == st.red && px[0][1] == 0 && px[0][3] == 0 && duty[4] == st.io);
  }
  effect_render(s.fx[0], &es, 1, false, 1249, px);
  CHECK(px[0][0] == 15);  // 6 % = 15.3 just before the drop
  // One colour ramps up from dark.
  CHECK(parse("STRIP=RAMP,RED", &s) && s.fx[0].ncolors == 1);
  effect_render(s.fx[0], &es, 1, false, 0, px);
  CHECK(px[0][0] == 0);
  effect_render(s.fx[0], &es, 1, false, 1000, px);
  CHECK(px[0][0] == 128);

  desc_is("io4=ramp,50,100,1250ms", "IO4=RAMP,50,100,1250MS");
  desc_is("IO5=RAMP,40,SLOW", "IO5=RAMP,0,40,SLOW");
  desc_is("IO5=RAMP,27.5,40,FAST,100MS", "IO5=RAMP,27.5,40,FAST,100MS");
  desc_is(dnd, "IO4=RAMP,50,100,1250MS;STRIP[0-11]=0,0,0,3,0;STRIP[12]=RAMP,1250MS,2/0/0/0/0,6/0/0/0/0;"
               "STRIP[13-299]=0,0,0,3,0");

  static State before;
  parse("BLUE,SLOW;IO5=26", &before);
  s = before;
  char err[96];
  for (const char* bad : {"IO4=RAMP", "IO4=RAMP,", "IO4=RAMP,1,2,3", "IO4=RAMP,50,100,OFF", "IO4=RAMP,50,100,99MS",
                          "IO4=RAMP,50,100,60001MS", "IO4=RAMP,50,1250", "IO4=RAMPS,50", "IO4=50,RAMP",
                          "IO4=RAMP,50,100,1250 MS", "STRIP=RAMP,50MS", "STRIP=RAMP,1.5MS", "STRIP=RAMP,MS"}) {
    bool rejected = !parse_command(bad, strlen(bad), &s, err, sizeof err);
    if (!rejected) fprintf(stderr, "accepted bad command %s\n", bad);
    CHECK(rejected);
  }
  CHECK(memcmp(&s, &before, sizeof s) == 0);
}

// SPARKLE: random positions flash for exactly one render (one frame), at the rate asked, over a background.
static void test_sparkle() {
  static State s;
  static EffectState es;
  static uint8_t out[20][kEffectChannels];
  CHECK(parse("STRIP=SPARKLE,0/0/0/0/40,0/0/0/3/0", &s) && s.fx[0].id == kSparkleFx && s.fx[0].ncolors == 2);
  effect_reset(&es, 7);
  auto flashes = [&](uint32_t now) {
    effect_render(s.fx[0], &es, 20, false, now, out);
    int lit = 0;
    for (int p = 0; p < 20; p++) {
      if (out[p][4] == 102) lit++;  // 40 % cool white
      else CHECK(out[p][4] == 0 && out[p][3] == 8);  // the 3 % warm white background
    }
    return lit;
  };
  CHECK(flashes(1000) == 0);  // the first render starts the clock
  CHECK(flashes(1040) == 1);  // 25 a second: one per 40 ms
  CHECK(flashes(1040) == 0);  // a flash lasts one render, and the same moment adds none
  CHECK(flashes(1060) == 0 && flashes(1080) == 1);
  int total = 0;
  for (uint32_t ms = 1082; ms <= 2080; ms += 2) total += flashes(ms);  // renders every 2 ms, like the strip
  CHECK(total >= 24 && total <= 26);
  CHECK(parse("STRIP=SPARKLE,FAST", &s) && s.fx[0].speed == 2);
  effect_reset(&es, 7);
  effect_render(s.fx[0], &es, 20, false, 0, out);
  effect_render(s.fx[0], &es, 20, false, 40, out);
  int fast = 0;
  for (int p = 0; p < 20; p++) fast += out[p][4] == 255;
  CHECK(fast == 2);  // 50 a second: two in 40 ms (on different positions with this seed)
  desc_is("strip=sparkle,0/0/0/0/40,30hz", "STRIP=SPARKLE,30HZ,0/0/0/0/40");
}

// PULSE: eases up and back down on a cosine, the whole cycle in one period, in step on the strip and IO pins.
static void test_pulse() {
  static State s;
  CHECK(pulse_level(500, 1000, 6000, 0) == 500 && pulse_level(500, 1000, 6000, 1500) == 750);
  CHECK(pulse_level(500, 1000, 6000, 3000) == 1000 && pulse_level(500, 1000, 6000, 4500) == 750);
  CHECK(pulse_level(500, 1000, 6000, 6000) == 500 && pulse_level(500, 1000, 6000, 60000 + 3000) == 1000);
  // Smooth: no step bigger than a small slice of the range anywhere, including where RAMP would drop.
  int worst = 0;
  for (uint32_t ms = 0; ms < 12000; ms += 10) {
    int d = abs((int)pulse_level(500, 1000, 6000, ms + 10) - (int)pulse_level(500, 1000, 6000, ms));
    if (d > worst) worst = d;
  }
  CHECK(worst <= 3);

  const char* brb =
      "IO4=PULSE,50,100,6000MS;IO5=PULSE,13,26,6000MS;STRIP=0,0,0,3,0;STRIP[12]=PULSE,1/0.4/0,5/2/0,6000MS";
  CHECK(parse(brb, &s) && s.io[4].wave == kWavePulse && s.io[5].wave == kWavePulse && s.io[5].from == 130);
  CHECK(s.fx_count == 1 && s.fx[0].id == kPulseFx && s.fx[0].ms == 6000 && s.pixel_fx[12] == 1);
  const int8_t pins[kChannels] = {4, 5, -1, -1};
  const Timing t = {250, 250, 1000, 1000};
  uint8_t duty[kIoPins];
  static EffectState es;
  uint8_t px[1][kEffectChannels];
  // Yellow keeps its 100:26 mix on the stack light all the way, and the pixel peaks with it.
  for (uint32_t ms : {0u, 1500u, 3000u, 4500u}) {
    io_duty(s, t, ms, pins, duty);
    CHECK(abs(duty[5] * 100 - duty[4] * 26) <= 100);
  }
  io_duty(s, t, 3000, pins, duty);
  effect_render(s.fx[0], &es, 1, false, 3000, px);
  CHECK(duty[4] == 255 && duty[5] == level_duty(260) && px[0][0] == 13 && px[0][1] == 5);  // 5 %, 2 % of 255
  io_duty(s, t, 6000, pins, duty);
  effect_render(s.fx[0], &es, 1, false, 6000, px);
  CHECK(duty[4] == level_duty(500) && px[0][0] == 3 && px[0][1] == 1);  // back at 1 %, 0.4 %

  desc_is("io4=pulse,50,100,6000ms", "IO4=PULSE,50,100,6000MS");
  desc_is("IO5=PULSE,40,SLOW", "IO5=PULSE,0,40,SLOW");
  desc_is("STRIP[12]=PULSE,1/0.4/0,5/2/0,6000MS", "STRIP[12]=PULSE,6000MS,1/0.4/0/0/0,5/2/0/0/0");
  char err[96];
  for (const char* bad : {"IO4=PULSE", "IO4=PULSE,1,2,3", "IO4=PULSES,50", "IO4=PULSE,50,100,OFF", "STRIP=PULSE,50MS"})
    CHECK(!parse_command(bad, strlen(bad), &s, err, sizeof err));
}

// PIX: physical pixels over the layout, either way along the strand.
static void test_pix() {
  static State s;
  CHECK(parse("PIX[12]=0,5,0", &s) && s.strip_set && s.px_set[12] && s.px[12][1] == 50 && !s.px_set[11]);
  CHECK(s.pixel[12][1] == 0 && s.pixel_fx[12] == 0);  // positions untouched
  CHECK(parse("PIX[38-20]=FIRE,FAST", &s) && s.fx_count == 1 && s.fx[0].physical && s.fx[0].first == 38 &&
        s.fx[0].last == 20 && s.px_fx[20] == 1 && s.px_fx[38] == 1 && s.px_fx[19] == 0 && s.px_fx[39] == 0);
  CHECK(parse("PIX[5-3]=1,2,3", &s) && s.px_set[3] && s.px_set[5]);
  CHECK(!parse("STRIP[5-3]=1,2,3", &s));  // positions still run forwards
  CHECK(!parse("PIX[300]=1,2,3", &s) && !parse("PIXEL[1]=1,2,3", &s) && !parse("PIX[1]x=1,2,3", &s));
  desc_is("STRIP=0,0,0,3,0;PIX[12]=0,5,0;PIX[26]=0,5,0", "STRIP=0,0,0,3,0;PIX[12]=0,5,0,0,0;PIX[26]=0,5,0,0,0");
  desc_is("pix[38-20]=fire,fast", "PIX[38-20]=FIRE,FAST");
  desc_is("PIX[3]=0,0,0", "PIX[3]=0,0,0,0,0");  // a dark PIX still covers the layout
  desc_is("IO4=100;PIX[12]=RAMP,2/0/0,6/0/0,1250MS", "IO4=100;PIX[12]=RAMP,1250MS,2/0/0/0/0,6/0/0/0/0");

  static StripEffects fx;
  static Layout fold, line;
  char lerr[96];
  CHECK(layout_parse("fold", 50, &fold, lerr, sizeof lerr) && layout_parse("line", 50, &line, lerr, sizeof lerr));
  const Timing t = {350, 150, 750, 250};
  const uint8_t rgb[3] = {0, 1, 2};
  static uint8_t px[50 * kStripChannels], fwd[50 * kStripChannels];
  auto pix = [&](uint8_t* b, int i) { return b + i * kStripChannels; };
  strip_effects_reset(&fx, 1);
  // On a fold, STRIP[3] is pixels 3 and 46; PIX[3] takes pixel 3 alone.
  CHECK(parse("STRIP[3]=100,0,0;PIX[3]=0,0,100", &s));
  strip_render(s, t, 0, fold, rgb, &fx, 50, px);
  CHECK(pix(px, 3)[2] == 255 && pix(px, 3)[0] == 0 && pix(px, 46)[0] == 255 && pix(px, 46)[2] == 0);
  // PIX is over STRIP whatever the order, and only pixels it names.
  CHECK(parse("PIX[3]=0,100,0;STRIP=0,0,0,100,0", &s));
  strip_render(s, t, 0, line, rgb, &fx, 50, px);
  CHECK(pix(px, 3)[1] == 255 && pix(px, 3)[3] == 0 && pix(px, 4)[3] == 255);
  // PIX blinks in its mode.
  CHECK(parse("PIX[7]=100,0,0,SLOW", &s));
  strip_render(s, t, 800, line, rgb, &fx, 50, px);
  CHECK(pix(px, 7)[0] == 0);
  strip_render(s, t, 100, line, rgb, &fx, 50, px);
  CHECK(pix(px, 7)[0] == 255);
  // A backwards effect is the forwards one mirrored.
  for (uint32_t ms : {300u, 900u, 1700u}) {
    CHECK(parse("PIX[0-9]=WIPE,RED", &s));
    strip_effects_reset(&fx, 5);
    strip_render(s, t, ms, line, rgb, &fx, 50, fwd);
    CHECK(parse("PIX[9-0]=WIPE,RED", &s));
    strip_effects_reset(&fx, 5);
    strip_render(s, t, ms, line, rgb, &fx, 50, px);
    bool mirrored = true, differs = false;
    for (int i = 0; i < 10; i++) {
      mirrored = mirrored && !memcmp(pix(px, i), pix(fwd, 9 - i), kStripChannels);
      differs = differs || memcmp(pix(px, i), pix(fwd, i), kStripChannels);
    }
    CHECK(mirrored);
    if (ms == 900) CHECK(differs);  // half way through the wipe the two directions differ
  }
  // Pixels past the strip are ignored.
  CHECK(parse("PIX[60]=100,0,0", &s));
  strip_render(s, t, 0, line, rgb, &fx, 50, px);
}

// Scenes, owner and presence in settings.ini.
static void test_scenes() {
  static Settings s;
  char err[96];
  defaults(&s);
  CHECK(apply_line(&s, "scene_busy=IO4=100;STRIP=0,0,0,3,0;PIX[12]=5,0,0", err, sizeof err));
  CHECK(s.scene_count == 1 && !strcmp(scene_command(s, "busy"), "IO4=100;STRIP=0,0,0,3,0;PIX[12]=5,0,0"));
  CHECK(apply_line(&s, "scene_busy = RED,FAST  # replaces it", err, sizeof err) && s.scene_count == 1);
  CHECK(!strcmp(scene_command(s, "busy"), "RED,FAST"));
  CHECK(!strcmp(scene_command(s, "dnd"), "RED,SLOW") && !strcmp(scene_command(s, "stale"), "OFF"));  // built in
  CHECK(scene_command(s, "focus") == nullptr);
  CHECK(apply_line(&s, "scene_focus-2=STRIP=SPARKLE,0/0/0/0/40", err, sizeof err) && scene_command(s, "focus-2"));
  for (const char* bad : {"scene_Busy=RED", "scene_=RED", "scene_x=PURPLE", "scene_x=", "scene_a.b=RED",
                          "scene_abcdefghijklmnopqrstuvwx=RED"}) {
    bool rejected = !apply_line(&s, bad, err, sizeof err);
    if (!rejected) fprintf(stderr, "accepted %s\n", bad);
    CHECK(rejected);
  }
  char longer[300];
  snprintf(longer, sizeof longer, "scene_long=%s", "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;"
           "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;"
           "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;"
           "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0;" "STRIP=0,0,0,3,0");
  CHECK(!apply_line(&s, longer, err, sizeof err) && strstr(err, "240"));
  for (int i = s.scene_count; i < kMaxScenes; i++) {
    char line[48];
    snprintf(line, sizeof line, "scene_s%d=GREEN", i);
    CHECK(apply_line(&s, line, err, sizeof err));
  }
  CHECK(!apply_line(&s, "scene_one_more=GREEN", err, sizeof err) && strstr(err, "16"));
  CHECK(remove_scene(&s, "busy") && s.scene_count == kMaxScenes - 1 && !strcmp(scene_command(s, "busy"), "RED"));
  CHECK(!remove_scene(&s, "busy"));

  CHECK(!follows_presence(s));
  CHECK(apply_line(&s, "owner=ann@example.com", err, sizeof err) && !follows_presence(s));
  CHECK(apply_line(&s, "presence=ctms/presence", err, sizeof err) && follows_presence(s));
  for (const char* bad : {"owner=a/b", "owner=a+b", "presence=ctms/#", "presence=/ctms", "presence=ctms//p",
                          "allow_config=maybe"}) {
    bool rejected = !apply_line(&s, bad, err, sizeof err);
    if (!rejected) fprintf(stderr, "accepted %s\n", bad);
    CHECK(rejected);
  }
  CHECK(!s.allow_config && apply_line(&s, "allow_config=true", err, sizeof err) && s.allow_config);
}

// The watchdog breadcrumb: step names, the record that survives a reset, and the reset report.
static void test_breadcrumb() {
  CHECK(!strcmp(step_name(kStepMqttConnect), "mqtt-connect") && !strcmp(step_name(kStepSdWrite), "sd-write"));
  CHECK(!strcmp(step_name(kStepWatchdogTest), "watchdog-test") && !strcmp(step_name(kStepBoot), "boot"));
  CHECK(!strcmp(step_name(kStepCount), "unknown") && !strcmp(step_name(255), "unknown"));
  for (int i = 0; i < kStepCount; i++) {  // every step has its own name, short enough for the status line
    CHECK(strcmp(step_name((uint8_t)i), "unknown") != 0 && strlen(step_name((uint8_t)i)) < 16);
    for (int j = 0; j < i; j++) CHECK(strcmp(step_name((uint8_t)i), step_name((uint8_t)j)) != 0);
  }

  CHECK(!strcmp(reset_cause_name(kCauseWdt), "watchdog") && !strcmp(reset_cause_name(kCausePor), "power-on"));
  CHECK(!strcmp(reset_cause_name(kCauseSyst), "software") && !strcmp(reset_cause_name(kCauseExt), "reset pin"));
  CHECK(!strcmp(reset_cause_name(0), "unknown"));

  Crumb c;
  memset(&c, 0, sizeof c);
  uint8_t step = 99;
  uint32_t up = 99;
  CHECK(!crumb_read(&c, &step, &up) && step == 99);  // zeroed RAM: no record
  crumb_write(&c, kStepMqttConnect, 3600);
  CHECK(crumb_read(&c, &step, &up) && step == kStepMqttConnect && up == 3600);
  crumb_write(&c, kStepDhcp, 0xFFFFFFFFu);  // uptime is millis() / 1000: any value, no wrap assumptions
  CHECK(crumb_read(&c, &step, &up) && step == kStepDhcp && up == 0xFFFFFFFFu);
  crumb_clear(&c);
  CHECK(!crumb_read(&c, &step, &up));

  // Damaged records are rejected: a torn write, a changed field, random RAM after a power-on.
  crumb_write(&c, kStepSdWrite, 120);
  Crumb bad = c;
  bad.uptime_s = 121;
  CHECK(!crumb_read(&bad, &step, &up));
  bad = c;
  bad.step = kStepStrip;
  CHECK(!crumb_read(&bad, &step, &up));
  bad = c;
  bad.step = 0x100 + kStepSdWrite;
  CHECK(!crumb_read(&bad, &step, &up));
  bad = c;
  bad.check ^= 1;
  CHECK(!crumb_read(&bad, &step, &up));
  bad = c;
  bad.magic = 0;  // the interrupt was cut off before the last store
  CHECK(!crumb_read(&bad, &step, &up));
  srand(7);
  int accepted = 0;
  for (int i = 0; i < 10000; i++) {
    uint32_t w[4];
    for (uint32_t& x : w) x = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
    memcpy(&bad, w, sizeof bad);
    bad.magic = kCrumbMagic;  // even with the magic right, random fields fail the check
    if (crumb_read(&bad, &step, &up)) accepted++;
  }
  CHECK(accepted == 0);

  char out[64];
  reset_report(out, sizeof out, kCauseWdt, true, kStepMqttConnect, 3600);
  CHECK(!strcmp(out, "watchdog in mqtt-connect after 3600 s"));
  reset_report(out, sizeof out, kCauseWdt, false, kStepMqttConnect, 3600);
  CHECK(!strcmp(out, "watchdog (no breadcrumb)"));
  reset_report(out, sizeof out, kCauseWdt, true, 200, 5);
  CHECK(!strcmp(out, "watchdog in unknown after 5 s"));
  reset_report(out, sizeof out, kCausePor, true, kStepMqttConnect, 3600);  // a crumb only counts after a WDT reset
  CHECK(!strcmp(out, "power-on"));
  reset_report(out, sizeof out, kCauseSyst, false, 0, 0);
  CHECK(!strcmp(out, "software"));
  char tiny[12];
  reset_report(tiny, sizeof tiny, kCauseWdt, true, kStepMqttConnect, 3600);
  CHECK(strlen(tiny) == sizeof tiny - 1 && !strncmp(tiny, "watchdog in", 11));
  reset_report(tiny, 0, kCauseWdt, true, kStepMqttConnect, 3600);  // no room: nothing written, no crash

  CHECK(kick_due(1250, 1000, 250) && !kick_due(1249, 1000, 250));
  CHECK(kick_due(300, 0xFFFFFFF0u, 250) && !kick_due(5, 0xFFFFFFF0u, 250));  // across the millis() wrap

  // WDT codes as the library's WdtPeriod enum and the registers use them: 0x7 is 1 s, 0xB is 16 s.
  CHECK(wdt_code_ms(0x7) == 1000 && wdt_code_ms(0x9) == 4000 && wdt_code_ms(0xA) == 8000);
  CHECK(wdt_code_ms(0xB) == 16000 && wdt_code_ms(0x6) == 500 && wdt_code_ms(0x0) == 7);
  CHECK(wdt_code_ms(0xC) == 0 && wdt_code_ms(0xF) == 0);  // reserved
  CHECK(wdt_period_fits(16000, 8000) && wdt_period_fits(12000, 8000));
  CHECK(!wdt_period_fits(8000, 8000) && !wdt_period_fits(11999, 8000) && !wdt_period_fits(0, 8000));
  duration_text(out, sizeof out, 16000);
  CHECK(!strcmp(out, "16 s"));
  duration_text(out, sizeof out, 500);
  CHECK(!strcmp(out, "500 ms"));
  duration_text(out, sizeof out, 7);
  CHECK(!strcmp(out, "7 ms"));
  duration_text(out, sizeof out, 0);
  CHECK(!strcmp(out, "0 ms"));
  duration_text(tiny, 3, 16000);
  CHECK(!strcmp(tiny, "16"));
  duration_text(tiny, 0, 16000);  // no room: nothing written, no crash
}

// Transitions: the old look fades into the new one, along the strip with sparkles, the light outputs crossfading.
static void test_transition() {
  static Transition tr;
  static Layout L;
  char err[64];
  const int n = 20;
  CHECK(layout_parse("line", n, &L, err, sizeof err));
  uint8_t from_duty[kIoPins] = {0, 0, 0, 0, 200, 0};
  static uint8_t from_pix[n * kStripChannels], pix[n * kStripChannels];
  for (int i = 0; i < n; i++) from_pix[i * kStripChannels + 0] = 100;  // all red
  auto green = [&]() {
    memset(pix, 0, sizeof pix);
    for (int i = 0; i < n; i++) pix[i * kStripChannels + 1] = 60;
  };

  transition_start(&tr, 1000, 2000, 51, from_duty, from_pix, n, 7);
  CHECK(transition_running(&tr, 1000));
  uint8_t duty[kIoPins] = {0, 0, 0, 0, 0, 100};
  transition_io(tr, 1000, duty);
  CHECK(duty[4] == 200 && duty[5] == 0);  // starts from the old duty
  uint8_t mid[kIoPins] = {0, 0, 0, 0, 0, 100};
  transition_io(tr, 2000, mid);
  CHECK(mid[4] == 100 && mid[5] == 50);  // halfway, eased
  green();
  transition_strip(&tr, 1000, L, n, pix);
  CHECK(pix[0] == 100 && pix[1] == 0 && pix[(n - 1) * kStripChannels] == 100);  // the old frame at the start

  // The front sweeps from position 0: early on the start of the strip has changed and the end hasn't.
  green();
  transition_strip(&tr, 1900, L, n, pix);
  const uint8_t* last = pix + (n - 1) * kStripChannels;
  CHECK(pix[1] > last[1] && last[0] == 100);

  // Sparkles: against the same transition without them, only brighter, only in the new colour (green), and only
  // while the front crosses (nothing after it has passed the strip).
  static Transition plain;
  static uint8_t base[n * kStripChannels];
  auto sparkle_run = [&](uint8_t sparkle, bool into_dark, int* brighter, int* other, int* late) {
    transition_start(&tr, 1000, 2000, sparkle, from_duty, from_pix, n, 7);
    transition_start(&plain, 1000, 2000, 0, from_duty, from_pix, n, 7);
    *brighter = *other = *late = 0;
    for (uint32_t t = 1000; t < 3000; t += 2) {
      green();
      if (into_dark) memset(pix, 0, sizeof pix);
      memcpy(base, pix, sizeof pix);
      transition_strip(&tr, t, L, n, pix);
      transition_strip(&plain, t, L, n, base);
      for (int i = 0; i < n * kStripChannels; i++) {
        if (pix[i] < base[i] || (pix[i] > base[i] && i % kStripChannels != (into_dark ? 0 : 1))) (*other)++;
        if (pix[i] > base[i]) {
          (*brighter)++;
          if (t > 2900) (*late)++;
        }
      }
    }
  };
  int brighter, other, late;
  sparkle_run(51, false, &brighter, &other, &late);
  CHECK(brighter > 50 && other == 0 && late == 0);
  sparkle_run(51, true, &brighter, &other, &late);  // into a dark look: the old colour, red
  CHECK(brighter > 50 && other == 0);
  sparkle_run(0, false, &brighter, &other, &late);  // transition_sparkle=0: none
  CHECK(brighter == 0 && other == 0);
  transition_start(&tr, 1000, 2000, 51, from_duty, from_pix, n, 7);

  // Done: the new look exactly, and the transition stops by itself.
  green();
  transition_strip(&tr, 2999, L, n, pix);
  CHECK(pix[0] == 0 && pix[1] == 60 && last[0] == 0 && last[1] == 60);
  CHECK(!transition_running(&tr, 3000));
  uint8_t end[kIoPins] = {0, 0, 0, 0, 0, 100};
  transition_io(tr, 3000, end);
  CHECK(end[4] == 0 && end[5] == 100);

  // transition=0: no transition, the new look at once; no old frame counts as dark.
  transition_start(&tr, 0, 0, 51, from_duty, nullptr, n, 7);
  CHECK(!transition_running(&tr, 0));
  transition_start(&tr, 0, 2000, 0, from_duty, nullptr, n, 7);
  green();
  transition_strip(&tr, 0, L, n, pix);
  CHECK(pix[1] == 0);

  // Settings.
  static Settings st;
  defaults(&st);
  CHECK(st.transition_ms == 2000 && st.transition_sparkle == 200);
  CHECK(apply_line(&st, "transition=500", err, sizeof err) && st.transition_ms == 500);
  CHECK(apply_line(&st, "transition=0", err, sizeof err) && st.transition_ms == 0);
  CHECK(!apply_line(&st, "transition=10001", err, sizeof err) && strstr(err, "transition"));
  CHECK(apply_line(&st, "transition_sparkle=37.5", err, sizeof err) && st.transition_sparkle == 375);
  CHECK(!apply_line(&st, "transition_sparkle=101", err, sizeof err));
}

int main() {
  test_commands();
  test_blink();
  test_settings();
  test_levels();
  test_brightness_commands();
  test_set_keys();
  test_strip();
  test_effects();
  test_ramp();
  test_sparkle();
  test_pulse();
  test_pix();
  test_scenes();
  test_breadcrumb();
  test_transition();
  if (failures) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  printf("all tests passed\n");
  return 0;
}
