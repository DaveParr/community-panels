/*
@Name: Vinyl DJ
@Author: DaveParr
@Description: A virtual record deck. Sets the clock, records audio in, and lets you slow, stop, scratch and push the record.
@Tags: clock, effect, looper, touch
@Preferred Panels: blocks
@Discussion: https://github.com/plinkysynth/community-panels/issues

A spinning record fills the pad grid and drives the clock out at a set BPM. Audio in is
recorded into PSRAM while the clock runs, and the record plays that buffer back.

  Press and hold   the record slows with pressure and the clock stops with it.
  Swipe backwards  plays the buffer in reverse. The clock and recording stay stopped.
  Swipe forwards   plays through the buffer faster until it catches the live input,
                   then the clock speeds up with the swipe.
  Let go           the record spins back up to speed; the clock restarts when the playhead is at live.

The clock only runs, and the buffer only records, while the playhead is at live input.
Stopping is immediate; the restart waits for the next clock-out pulse edge so buffer and pulses start together.
Bottom left: BPM down, BPM up, clock-out rate (x1, x2, x4, x8 pulses per beat; default x4).
Bottom right, right to left: PLAY/LIVE (release stop, jump to live input), STOP (toggle the motor),
CLEAR (wipe the buffer), TAP (tap tempo). The BPM and rate pads blink with the clock.
Top row: how far behind live the playhead is (full bar = whole buffer).
*/
#define PANEL_PAD_COLOR BLUE

struct vinyl_dj : panel_t {
  // ---- geometry -----------------------------------------------------------------------------
  static constexpr float CX = 7.5f, CY = 7.5f;  // record centre in pad coordinates
  static constexpr float RADIUS = 7.2f;         // pads further than this from the centre are not record
  static constexpr float HUB = 1.9f;            // label radius
  static constexpr float NOM_RAD_S = 3.4907f;   // 33 1/3 rpm in radians per second
  static constexpr float MAX_SPEED = 4.f;       // fastest push or reverse swipe, in multiples of normal
  static constexpr int LAG_MIN = 4;             // playhead never closer than this to the write head (frames)
  static constexpr int OLD_MARGIN = 80;         // playhead stays this far inside the oldest data: a whole block (64) is written before it reads, plus interpolation taps
  static constexpr int CATCH_FRAMES = 128;      // lag below this: caught up
  static constexpr uint32_t CATCH_LO = 256;     // lag below this: clock follows the push fully
  static constexpr uint32_t CATCH_HI = 2048;    // lag above this: clock stays at the set BPM
  static constexpr int MAX_FRAMES = 1 << 20;    // 32.8 s of stereo at 32 kHz = 4 MiB of PSRAM

  // ---- shared between UI, sequence and DSP (single-word reads and writes) --------------------
  volatile float cmd_speed = 1.f;    // record speed: 1 normal, 0 stopped, negative reverse
  volatile uint32_t lag_frames = 0;  // how far the playhead is behind live input
  volatile bool live_req = false;
  volatile bool clear_req = false;   // wipe the buffer: write head and playhead back to zero
  bool deck_stopped = false;         // STOP pad: motor off, the record coasts to a halt and stays there
  volatile bool rec_on = true;       // buffer records only while the clock runs

  // ---- clock (sequence context) --------------------------------------------------------------
  float base_bpm = 120.f;
  float last_bpm = 0.f;
  bool clock_running = true;
  int clk_mult = 4;     // clock-out pulses per beat: the system's PPQN-1 pulse train is run at this multiple
  bool restart_pending = false;  // waiting for the next pulse edge to restart the clock
  uint32_t restart_idx = 0;
  bool behind = false;  // playhead is behind live: clock held stopped

  // ---- UI -------------------------------------------------------------------------------------
  float speed = 1.f;
  float ux = 1.f, uy = 0.f;          // unit vector to the spoke marker, rotates with the record
  bool had_touch = false;
  float prev_x = 0.f, prev_y = 0.f;  // finger centroid relative to the centre, previous frame
  float finger_w = 0.f;              // smoothed finger angular velocity, rad/s, clockwise positive
  int clear_flash_us = 0;
  volatile int tap_wait_us = 0;      // after a tap: leave the tempo alone while the system applies it
  int bpm_hold_us = 0, bpm_repeat_us = 0, bpm_show_us = 0;

  // ---- DSP ------------------------------------------------------------------------------------
  stereo16_t *volatile buf = nullptr;
  uint32_t mask = 0;
  int64_t cap = 0;
  int64_t wabs = 0;      // frames written since the buffer was reset
  int64_t pos_q16 = 0;   // playhead in frames, Q16, same count as wabs
  float dsp_speed = 1.f;
  float gain = 0.f;

  // -------------------------------------------------------------------------------------------
  void init_runtime() {
    buf = nullptr;
    uint32_t frames = get_psram_size() / (uint32_t)sizeof(stereo16_t);
    uint32_t n = 1;
    while ((n << 1) <= frames && (n << 1) <= (uint32_t)MAX_FRAMES) n <<= 1;
    wabs = 0;
    pos_q16 = 0;
    dsp_speed = 1.f;
    gain = 0.f;
    cmd_speed = speed = 1.f;
    lag_frames = 0;
    live_req = false;
    clear_req = false;
    tap_wait_us = 0;
    deck_stopped = false;
    rec_on = true;
    ux = 1.f;
    uy = 0.f;
    had_touch = false;
    finger_w = 0.f;
    clock_running = true;
    behind = false;
    restart_pending = false;
    clk_mult = 4;
    last_bpm = 0.f;
    if (n >= 16384) {
      mask = n - 1;
      cap = n;
      buf = (stereo16_t *)get_psram_ptr();
    } else {
      printf("vinyl_dj: no PSRAM, clock only\n");
    }
    enable_system_bpm_buttons(false);
    set_clock_source(CLOCK_SOURCE_INTERNAL);
  }

  void on_setup_default_panel_state() override {
    panel_t::on_setup_default_panel_state();
    init_runtime();
  }
  void on_load_finished() override { init_runtime(); }

  // ---- clock ----------------------------------------------------------------------------------
  void on_sequence(int delta_time_us) override {
    (void)delta_time_us;
    float s = cmd_speed;
    float ratio;
    // The clock only runs while the playhead is at live input. Behind live (playing buffered audio) it is stopped,
    // with hysteresis so it does not chatter at the boundary.
    const uint32_t lag = lag_frames;
    behind = behind ? (lag > (uint32_t)CATCH_FRAMES) : (lag > (uint32_t)(CATCH_FRAMES * 2));
    if (behind) {
      ratio = 0.f;
    } else if (s <= 0.f) {
      ratio = 0.f;
    } else if (s <= 1.f) {
      ratio = s;
    } else {
      // Pushing forwards: the clock only speeds up once the playhead has caught up with live input.
      float k = clampf(((float)CATCH_HI - (float)lag) / (float)(CATCH_HI - CATCH_LO), 0.f, 1.f);
      ratio = 1.f + (s - 1.f) * k;
    }
    ratio = minf(ratio, MAX_BPM / base_bpm);
    float min_ratio = MIN_BPM / base_bpm;
    bool run = clock_running ? (ratio >= min_ratio) : (ratio >= min_ratio * 1.15f);
    if (run) {
      float bpm = base_bpm * ratio;
      if (tap_wait_us == 0 && fabsf(bpm - last_bpm) > 0.05f) {
        set_tempo_bpm(bpm, true);
        last_bpm = bpm;
      }
      if (is_transport_stopped()) {
        // Restart on a pulse boundary: wait for the free-running clock (it keeps moving while stopped) to cross
        // the next pulse edge, put the transport phase on a pulse edge, then start. Recording starts with it,
        // so the buffer and the clock-out pulses begin together.
        const uint32_t unit = 65536u / (uint32_t)clk_mult;
        const uint32_t idx = freerunning_clock_32bit() / unit;
        if (!restart_pending) {
          restart_pending = true;
          restart_idx = idx;
        } else if (idx != restart_idx) {
          restart_pending = false;
          const int64_t u = (int64_t)unit;
          seek_transport_phase(((get_clock_phase() + u - 1) / u) * u);
          start_transport();
        }
      } else {
        restart_pending = false;
      }
    } else {
      restart_pending = false;
      if (!is_transport_stopped()) stop_transport();  // stopping is immediate: it must feel like a hand on the record
    }
    clock_running = run;
    rec_on = run && !is_transport_stopped();  // the buffer is tape: it records only while the clock runs
    // Drive the clock-out jack from the transport phase (the system pulses it at its own clock-out PPQN).
    set_cv_clock_out_from_clock_phase(is_transport_playing(), get_clock_phase() * clk_mult);
  }

  // ---- touch, record physics, LEDs -----------------------------------------------------------
  static uint32_t rgb(int r, int g, int b) { return LED_RGB(clampi(r, 0, 31), clampi(g, 0, 31), clampi(b, 0, 31)); }

  void bpm_step(int dir) {
    base_bpm = clampf(base_bpm + (float)dir, 40.f, 240.f);
    bpm_show_us = 1200000;
  }

  // Flash brightness 0..20, brightest at the start of a beat (phase 0) and fading over the first quarter.
  static int flash(int frac_q16) {
    return frac_q16 < 16384 ? (20 * (16384 - frac_q16)) / 16384 : 0;
  }

  // Of the pads x0..x1 in the bottom row that were pressed this frame, the one with the highest pressure, or -1.
  static int strongest_new_pad(int x0, int x1) {
    int best = -1, bp = 0;
    for (int x = x0; x <= x1; ++x) {
      if (!get_touch_pressed(x, 15)) continue;
      int p = get_touch_pressure_xy(x, 15);
      if (best < 0 || p > bp) best = x, bp = p;
    }
    return best;
  }

  void update_record(float dt, bool read_touch) {
    // find the touch inside the record
    int pmax = 0;
    float sum = 0.f, sx = 0.f, sy = 0.f;
    for (int y = 0; read_touch && y < 16; ++y) {
      for (int x = 0; x < 16; ++x) {
        float dx = (float)x - CX, dy = (float)y - CY;
        if (dx * dx + dy * dy > RADIUS * RADIUS) continue;
        int p = get_touch_pressure_xy(x, y);
        if (p < 8) continue;
        pmax = maxi(pmax, p);
        sum += (float)p;
        sx += (float)p * dx;
        sy += (float)p * dy;
      }
    }
    bool touching = pmax >= 10 && sum > 0.f;
    if (touching) {
      float cx = sx / sum, cy = sy / sum;
      float r = sqrtf(cx * cx + cy * cy);
      float pr = sqrtf(prev_x * prev_x + prev_y * prev_y);
      if (had_touch && r > 1.2f && pr > 1.2f) {
        float s_ang = (prev_x * cy - prev_y * cx) / (pr * r);  // sin of the swept angle, clockwise positive
        float inst = clampf(s_ang, -0.6f, 0.6f) / dt;
        finger_w += (inst - finger_w) * dt / (0.03f + dt);
      } else if (!had_touch) {
        finger_w = 0.f;
      } else {
        finger_w *= 0.8f;
      }
      prev_x = cx;
      prev_y = cy;
      float pn = clampf((float)touch_pressure_curve_q7(pmax) / 127.f, 0.f, 1.f);
      float rel = finger_w / NOM_RAD_S;
      float m = clampf((fabsf(rel) - 0.15f) / 0.35f, 0.f, 1.f);  // 0 = held still, 1 = clearly dragging
      float brake = clampf(1.f - 1.25f * pn, 0.f, 1.f);            // pressure slows the record
      float drag = clampf(rel, -MAX_SPEED, MAX_SPEED);             // a moving finger sets the speed
      float target = brake + (drag - brake) * m;
      speed += (target - speed) * dt / (0.03f + dt);
    } else {
      finger_w = 0.f;
      speed += ((deck_stopped ? 0.f : 1.f) - speed) * dt / (0.30f + dt);  // motor spins the record back up (or down when stopped)
    }
    had_touch = touching;
    speed = clampf(speed, -MAX_SPEED, MAX_SPEED);
    cmd_speed = speed;

    // rotate the spoke marker
    float d = speed * NOM_RAD_S * dt;
    float c = 1.f - d * d * 0.5f, sn = d - d * d * d * (1.f / 6.f);
    float nx = ux * c - uy * sn, ny = ux * sn + uy * c;
    float n = sqrtf(nx * nx + ny * ny);
    ux = nx / n;
    uy = ny / n;
  }

  void on_ui(int delta_time_us) override {
    float dt = clampf((float)delta_time_us * 1e-6f, 0.001f, 0.05f);
    // Only act on touches and draw while page 0 is in view. System pages (Sens, settings) scroll over it.
    const bool page0 = (scroll_y == 0);
    update_record(dt, page0);
    if (!page0) return;

    // BPM pads (bottom left) and LIVE pad (bottom right)
    // Neighbouring pads in the bottom row pick up each other's pressure, so one finger can register on two.
    // Only the pad with the strongest pressure among those that went down this frame counts.
    const int hit = strongest_new_pad(12, 15);
    const int hit_l = strongest_new_pad(0, 2);
    int dir = get_touch_down(0, 15) ? -1 : (get_touch_down(1, 15) ? 1 : 0);
    if (dir) {
      if (hit_l == 0 || hit_l == 1) {
        bpm_step(dir);
        bpm_hold_us = bpm_repeat_us = 0;
      } else {
        bpm_hold_us += delta_time_us;
        if (bpm_hold_us > 350000) {
          bpm_repeat_us += delta_time_us;
          while (bpm_repeat_us >= 70000) {
            bpm_repeat_us -= 70000;
            bpm_step(dir);
          }
        }
      }
    } else {
      bpm_hold_us = bpm_repeat_us = 0;
    }
    if (hit == 15) {                                                  // PLAY: release STOP and go back to live input
      live_req = true;
      deck_stopped = false;
    }
    if (hit == 14) deck_stopped = !deck_stopped;      // STOP: toggle the motor
    if (hit == 13) {                                                  // CLEAR: wipe the buffer, restart at live
      clear_req = true;
      deck_stopped = false;
      clear_flash_us = 350000;
    }
    if (hit == 12) {                                                  // TAP: tap tempo sets the BPM
      on_clock_tap();
      tap_wait_us = 250000;  // on_sequence must not overwrite the tapped tempo; it is read back below
    }
    if (hit_l == 2) {  // cycle the clock-out rate: 1, 2, 4, 8 pulses per beat
      clk_mult = clk_mult >= 8 ? 1 : clk_mult * 2;
      bpm_show_us = 1200000;
    }
    if (bpm_show_us > 0) bpm_show_us -= delta_time_us;
    if (clear_flash_us > 0) clear_flash_us -= delta_time_us;
    if (tap_wait_us > 0) {
      tap_wait_us -= delta_time_us;
      if (tap_wait_us <= 0) {
        tap_wait_us = 0;
        base_bpm = clampf(get_tempo_bpm(), 40.f, 240.f);  // adopt what the taps set
        last_bpm = 0.f;
        bpm_show_us = 1200000;
      }
    }

    // record colour shows the state
    int hr, hg, hb;  // spoke colour
    if (deck_stopped && speed < 0.1f) {
      hr = 31, hg = 0, hb = 0;
    } else if (speed < -0.05f) {
      hr = 24, hg = 0, hb = 31;
    } else if (speed < 0.1f) {
      hr = 31, hg = 0, hb = 0;
    } else if (speed < 0.9f) {
      hr = 31, hg = 22, hb = 0;
    } else if (speed < 1.1f) {
      hr = 0, hg = 28, hb = 10;
    } else {
      hr = 31, hg = 13, hb = 0;
    }

    leds_clear();
    for (int y = 0; y < 16; ++y) {
      for (int x = 0; x < 16; ++x) {
        float dx = (float)x - CX, dy = (float)y - CY;
        float rr = sqrtf(dx * dx + dy * dy);
        if (rr > RADIUS) continue;
        int r, g, b;
        if (rr < HUB) {
          r = hr / 3, g = hg / 3, b = hb / 3;
        } else {
          bool groove = ((int)(rr * 1.2f)) & 1;
          r = 1, g = 1, b = groove ? 4 : 2;
          float t = dx * ux + dy * uy;
          float perp = fabsf(dx * uy - dy * ux);
          if (t > 0.f && perp < 0.75f) r = hr, g = hg, b = hb;
        }
        int p = get_touch_pressure_xy(x, y);
        if (p > 8) {
          int w = clampi(p / 10, 0, 20);
          r += w, g += w, b += w;
        }
        set_led(x, y, rgb(r, g, b));
      }
    }

    // top row: how far behind live
    int lit = (int)(16.f * (float)lag_frames / (float)(cap > 0 ? cap : 1) + 0.999f);
    if (lag_frames < 2048) lit = 0;
    for (int x = 0; x < 16; ++x) {
      if (clear_flash_us > 0) set_led(x, 0, WHITE);  // CLEAR confirmation: the whole top row flashes
      else if (x < lit) set_led(x, 0, rgb(20, 8, 0));
      else if (x == 0) set_led(x, 0, rgb(0, 6, 2));
    }

    // controls
    // The BPM pads blink on every beat and the rate pad blinks on every clock-out pulse, while the clock runs.
    int64_t ph = get_clock_phase();
    bool run = is_transport_playing();
    int beat_fl = run ? flash((int)(ph & 0xffff)) : 0;
    int pulse_fl = run ? flash((int)((ph * clk_mult) & 0xffff)) : 0;
    set_led(0, 15, get_touch_down(0, 15) ? WHITE : rgb(4 + beat_fl / 3, 4 + beat_fl / 2, 8 + beat_fl));
    set_led(1, 15, get_touch_down(1, 15) ? WHITE : rgb(4 + beat_fl / 3, 4 + beat_fl / 2, 8 + beat_fl));
    set_led(2, 15, get_touch_down(2, 15) ? WHITE : rgb(8 + pulse_fl, 0, 12 + pulse_fl));  // purple
    set_led(15, 15, get_touch_down(15, 15) ? WHITE : rgb(0, 8, 3));                          // PLAY
    set_led(14, 15, get_touch_down(14, 15) ? WHITE : (deck_stopped ? rgb(24, 0, 0) : rgb(8, 0, 0)));  // STOP
    set_led(13, 15, get_touch_down(13, 15) ? WHITE : rgb(8, 5, 0));                          // CLEAR
    set_led(12, 15, get_touch_down(12, 15) ? WHITE : rgb(4 + beat_fl / 3, 4 + beat_fl / 2, 8 + beat_fl));  // TAP

    if (bpm_show_us > 0) {
      char s[8];
      snprintf(s, sizeof(s), "%d", (int)(base_bpm + 0.5f));
      leds_draw_string_centered(8, 6, FONT_4, WHITE, s, true);
      snprintf(s, sizeof(s), "x%d", clk_mult);  // clock-out pulses per beat
      leds_draw_string_centered(8, 11, FONT_4, rgb(16, 0, 24), s, true);  // purple, same as the rate pad
    }
  }

  // ---- audio ------------------------------------------------------------------------------------
  static inline float hermite(float xm1, float x0, float x1, float x2, float t) {
    float c1 = 0.5f * (x1 - xm1);
    float c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
  }

  bool on_dsp(const int16_t *in, int16_t *out, mix_buffers_t *mix_buffers_out) override {
    stereo16_t *b = buf;
    if (!b) return panel_t::on_dsp(in, out, mix_buffers_out);
    if (clear_req) {
      clear_req = false;
      wabs = 0;
      pos_q16 = 0;
      gain = 0.f;
    }
    const uint32_t m = mask;
    const int64_t w0 = wabs;
    const bool rec = rec_on;
    if (rec) {
      for (int i = 0; i < BLOCK_SIZE; ++i) b[(uint32_t)(w0 + i) & m] = make_stereo16(in[i * 2], in[i * 2 + 1]);
      wabs = w0 + BLOCK_SIZE;
    }
    if (live_req) {
      live_req = false;
      pos_q16 = (w0 - LAG_MIN) * 65536;
    }
    const float s0 = dsp_speed, s1 = cmd_speed;
    dsp_speed = s1;
    for (int i = 0; i < BLOCK_SIZE; ++i) {
      float s = s0 + (s1 - s0) * ((float)(i + 1) * (1.f / (float)BLOCK_SIZE));
      int64_t now = rec ? w0 + i : w0;  // write head: frozen while not recording
      pos_q16 += (int64_t)(s * 65536.f);
      int64_t oldest = now - cap + OLD_MARGIN;
      if (oldest < 0) oldest = 0;
      int64_t live = (now - LAG_MIN) * 65536;
      bool at_oldest = false;
      if (pos_q16 < oldest * 65536) {
        pos_q16 = oldest * 65536;
        at_oldest = true;
      }
      if (pos_q16 > live) pos_q16 = live;
      if (pos_q16 < 0) pos_q16 = 0;
      int64_t idx = pos_q16 >> 16;
      float t = (float)(pos_q16 & 0xffff) * (1.f / 65536.f);
      stereo16_t a = b[(uint32_t)(idx - 1) & m], c = b[(uint32_t)idx & m];
      stereo16_t d = b[(uint32_t)(idx + 1) & m], e = b[(uint32_t)(idx + 2) & m];
      float l = hermite(a.l, c.l, d.l, e.l, t);
      float r = hermite(a.r, c.r, d.r, e.r, t);
      float tg = (at_oldest && s < 0.f) ? 0.f : clampf(fabsf(s) * 3.f, 0.f, 1.f);
      gain += (tg - gain) * 0.004f;
      // Own the final output so the live input is not mixed in underneath.
      out[i * 2] = (int16_t)clampi((int)(l * gain), -32768, 32767);
      out[i * 2 + 1] = (int16_t)clampi((int)(r * gain), -32768, 32767);
    }
    int64_t lag = wabs - (pos_q16 >> 16);
    lag_frames = (uint32_t)(lag < 0 ? 0 : lag);
    (void)mix_buffers_out;
    return true;
  }
};
