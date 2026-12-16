// ysp_hid_echo.ino - an echo board over Raw HID with its own timestamps, for
// ysp/hid.h latency tests.
//
// DRAFT. Not compiled, not flashed and not run. Written with
// docs/hid_design.md (section 6.1) before ysp/hid.h exists. Compile it for
// a Teensy 4.0 and check it against the bench (hid_design.md, section 10,
// step 4) before any number rests on it.
//
// ysp_echo over Raw HID instead of USB serial: the same board, the same
// micros() stamps, so the bench can compare the two transports on one board
// (hid_design.md, section 6.2). The board stamps each command when it reads
// the command's report and stamps each answer just before it hands the answer
// to USB; a clock fit on the host (BRACKET pairs, ysp/rt.h) maps those stamps
// to the host clock.
//
// Teensy 4.0 and 4.1 only, with Tools > USB Type set to "Raw HID". Teensyduino
// then uses VID 0x16C0, PID 0x0486, usage page 0xFFAB, usage 0x0200 and
// 64-byte reports in both directions with no report IDs (teensy4/usb_desc.h).
// The ysp/hid.h match key is "hid:16C0:0486::FFAB:0200:". At 480 Mbit/s the
// core asks for bInterval 1, which is one 125 us microframe for a high-speed
// interrupt endpoint (USB 2.0, 9.6.6); read the descriptor the board really
// sends with lsusb -v before relying on it.
//
// Host to board: one 64-byte output report. Byte 0 is the command, bytes 4 to
// 7 and 8 to 11 are two little-endian uint32 arguments, the rest is ignored.
//   'e' seq        echo: answer 'R' (a = seq, b = t_rx)
//   'q' seq        timer query: answer 'Q' (a = seq, b = t_rx)
//   's' hz n       stream n reports 'A' (a = k, k = 1..n) at hz reports per
//                  second (1 to 8000); a new 's' replaces a running stream
//   'x'            stop the stream
//   'g'            answer 'G' (a = the longest gap between two passes of
//                  loop() since the last 'g', in us; b = sends that failed
//                  since the last 'g')
//   'i'            answer 'I' with the text "ysp-hid-echo 1 teensy" from
//                  byte 12, NUL-terminated
// Anything else is ignored. Commands are read while a stream runs.
//
// Board to host: one 64-byte input report, zero-filled.
//   byte 0         the type: 'R', 'Q', 'A', 'G' or 'I'
//   bytes 1 to 3   0
//   bytes 4 to 7   count: input reports this board has sent, from 1. A jump
//                  on the host is a report lost between the board and the
//                  host's reader (ysp/hid.h cannot see the OS's drops)
//   bytes 8 to 11  t: micros() just before the report is handed to USB
//   bytes 12 to 15 a (see each command)
//   bytes 16 to 19 b
// All numbers are little-endian uint32. micros() wraps every 71.6 minutes;
// the host unwraps.
//
// Where the stamps sit. RawHID.recv() copies a received report from the
// core's buffer; loop() polls it and takes micros() when it returns one, so
// t_rx is late after the USB interrupt by at most one loop pass, which 'g'
// reports. t is taken before RawHID.send(); the copy to the USB buffer comes
// after it. RawHID.send() waits up to kSendTimeoutMs for a free transmit
// buffer when the host does not poll; a send that times out does not count
// and adds 1 to the 'G' report's b.
//
// Public domain / MIT-0, as the rest of ysp.

#if !defined(TEENSYDUINO)
#error "ysp_hid_echo is for a Teensy (Teensyduino)"
#endif
#if !defined(USB_RAWHID)
#error "Set Tools > USB Type to Raw HID"
#endif

static const uint16_t kSendTimeoutMs = 10;
static const uint32_t kMaxHz = 8000;    // one report per 125 us microframe

static uint8_t rx[64];
static uint8_t tx[64];

static uint32_t sent = 0;               // the count in bytes 4 to 7
static uint32_t send_fail = 0;

static bool streaming = false;
static uint32_t stream_period = 1000;
static uint32_t stream_next = 0;
static uint32_t stream_k = 0;
static uint32_t stream_n = 0;

static uint32_t loop_prev = 0;
static uint32_t loop_gap = 0;

static void put_u32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

// The count goes up only for a report the core accepted, so a gap on the
// host means a report lost after this board handed it over.
static void send_report(char type, uint32_t a, uint32_t b) {
  memset(tx, 0, sizeof tx);
  tx[0] = (uint8_t)type;
  put_u32(tx + 4, sent + 1);
  put_u32(tx + 12, a);
  put_u32(tx + 16, b);
  put_u32(tx + 8, micros());            // last, so the copy is not in the stamp
  if (RawHID.send(tx, kSendTimeoutMs) > 0) sent++;
  else send_fail++;
}

static void send_ident() {
  static const char kText[] = "ysp-hid-echo 1 teensy";
  memset(tx, 0, sizeof tx);
  tx[0] = 'I';
  put_u32(tx + 4, sent + 1);
  memcpy(tx + 12, kText, sizeof kText);  // with its NUL
  put_u32(tx + 8, micros());
  if (RawHID.send(tx, kSendTimeoutMs) > 0) sent++;
  else send_fail++;
}

static void handle(uint32_t t_rx) {
  uint32_t a = get_u32(rx + 4);
  uint32_t b = get_u32(rx + 8);
  switch (rx[0]) {
    case 'e': send_report('R', a, t_rx); break;
    case 'q': send_report('Q', a, t_rx); break;
    case 's':
      if (a >= 1 && a <= kMaxHz && b >= 1) {
        stream_period = 1000000u / a;
        stream_n = b;
        stream_k = 0;
        stream_next = micros();
        streaming = true;
      }
      break;
    case 'x': streaming = false; break;
    case 'g':
      send_report('G', loop_gap, send_fail);
      loop_gap = 0;
      send_fail = 0;
      break;
    case 'i': send_ident(); break;
    default: break;
  }
}

void setup() {
}

void loop() {
  uint32_t now = micros();
  if (loop_prev != 0 && now - loop_prev > loop_gap) loop_gap = now - loop_prev;
  loop_prev = now;
  // commands: the stamp is taken when recv() returns the report
  while (RawHID.recv(rx, 0) > 0) {
    uint32_t t = micros();
    handle(t);
  }
  // the stream: a late report is sent at once and the schedule is kept, so
  // the k of each report says which slot it belongs to
  if (streaming && (int32_t)(micros() - stream_next) >= 0) {
    stream_k++;
    stream_next += stream_period;
    send_report('A', stream_k, 0);
    if (stream_k >= stream_n) streaming = false;
  }
}
