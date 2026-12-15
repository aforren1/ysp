/* timeline_test_periodic.h - PERIODIC and SLOTS (v0.9.0), included by
 * timeline_test.c after its helpers. Written by the writer of the
 * implementation, so a misreading can be in the header, the manual and
 * these checks alike. Three things limit that: a periodic segment is
 * compared bit for bit with ytl_sample() on a repeat track built here from
 * the manual's keys (the path the earlier, blind tests cover), the square
 * and the cosine are also checked against formulas written here, and
 * ytl_value_at() is compared with an evaluate of the same slot on a twin
 * timeline. */

#define PD_KEYS 4096
static ytl_key g_pdk[PD_KEYS], g_pdk2[PD_KEYS];
static ytl_timeline g_ptl, g_ptl2;
static ytl_event g_pst[64], g_pst2[64];

static ytl_periodic_desc pd_time(int wave, int64_t period, float lo, float hi) {
    ytl_periodic_desc d;
    memset(&d, 0, sizeof d);
    d.wave = wave;
    d.period_ns = period;
    d.lo = lo;
    d.hi = hi;
    return d;
}

static ytl_periodic_desc pd_frame(int wave, int slots, double slot_ns, float lo, float hi) {
    ytl_periodic_desc d = pd_time(wave, 0, lo, hi);
    d.slots = slots;
    d.slot_ns = slot_ns;
    return d;
}

/* The repeat track the manual says a segment from s is: 2 STEP keys or 3
 * COSINE keys from the origin s - phase, repeating every period. */
static bool pd_ref(const ytl_periodic_desc* d, int64_t s, ytl_key* k, ytl_track* tr, int64_t* origin) {
    ytl_periodic_info inf = {0};
    int64_t o;
    if (!ytl_periodic_resolve(d, &inf)) return false;
    o = s - inf.phase_ns;
    memset(tr, 0, sizeof *tr);
    if (d->wave == YTL_WAVE_SQUARE) {
        k[0] = mkkey(o, d->hi, YTL_EASE_STEP);
        k[1] = mkkey(o + inf.high_ns, d->lo, YTL_EASE_STEP);
        tr->n_keys = 2;
    } else {
        k[0] = mkkey(o, d->hi, YTL_EASE_COSINE);
        k[1] = mkkey(o + inf.period_ns / 2, d->lo, YTL_EASE_COSINE);
        k[2] = mkkey(o + inf.period_ns, d->hi, YTL_EASE_COSINE);
        tr->n_keys = 3;
    }
    tr->keys = k;
    /* frame-locked: pd_sample() folds by the unrounded period */
    tr->period_ns = d->slots ? 0 : inf.period_ns;
    if (origin) *origin = o;
    return true;
}

/* The manual's fold: time-locked, the repeat track's; frame-locked, t -
 * origin folded by slots x slot_ns in double, then the cycle's keys. */
static double pd_sample(const ytl_periodic_desc* d, const ytl_track* tr, int64_t o, int64_t t) {
    if (d->slots && t > o) {
        double P = (double)d->slots * d->slot_ns, x = (double)(t - o), r = x - floor(x / P) * P;
        if (!(r >= 0.0 && r < P)) r = 0.0;
        t = o + (int64_t)r;
    }
    return ytl_sample(tr, t);
}

/* The wave from its definition, apart from the keys: floor division for
 * the cycle, cos() for the sine. */
static double pd_formula(const ytl_periodic_desc* d, int64_t o, int64_t t) {
    ytl_periodic_info inf = {0};
    double x, P;
    memset(&inf, 0, sizeof inf);
    if (!ytl_periodic_resolve(d, &inf) || inf.period_ns <= 0) return 0.0;
    P = d->slots ? (double)d->slots * d->slot_ns : (double)inf.period_ns;
    x = fmod((double)(t - o), P);
    if (x < 0) x += P;
    if (d->wave == YTL_WAVE_SQUARE) return x < (double)inf.high_ns ? d->hi : d->lo;
    return 0.5 * ((double)d->hi + d->lo) + 0.5 * ((double)d->hi - d->lo) * cos(6.283185307179586 * x / P);
}

static int64_t pd_lead(int64_t period) { return (int64_t)(0.5 * (double)period); }

static const double pd_slots_ns[] = { 16666666.666666666, 6944444.444444444, 4166666.6666666665, 2000000.0,
                                      694444.44444444444, 2083333.3333333333 };

static ytl_periodic_desc pd_random(void) {
    ytl_periodic_desc d;
    int wave = rnd_int(2);
    float lo = (float)rnd_int(200) / 64.0f - 1.0f, hi = (float)rnd_int(200) / 64.0f - 1.0f;
    if (rnd_int(2)) d = pd_time(wave, rnd_range(YRT_MS(2), YRT_MS(400)), lo, hi);
    else d = pd_frame(wave, 2 + rnd_int(40), pd_slots_ns[rnd_int(6)] * (1.0 + 1e-5 * (double)(rnd_int(200) - 100)), lo, hi);
    if (rnd_int(3)) d.phase = (double)(rnd_int(4001) - 2000) / 100.0;
    if (wave == YTL_WAVE_SQUARE && rnd_int(3)) d.duty = (float)(1 + rnd_int(99)) / 100.0f;
    return d;
}

/* 1. A segment against ytl_sample() on its repeat track, bit for bit, at
 * random onsets and periods, through the evaluate and ytl_value_at(). */
static void test_periodic_sample(void) {
    int trial, bad = 0, badf = 0, badb = 0;
    long reads = 0;
    for (trial = 0; trial < 400; trial++) {
        ytl_periodic_desc d;
        ytl_key rk[3];
        ytl_track ref = {0};
        ytl_periodic_info inf = {0};
        ytl_seq q;
        int64_t s, o = 0, on, rc;
        int k;
        g_rng = 51000 + (uint64_t)trial;
        do d = pd_random(); while (!ytl_periodic_resolve(&d, &inf));
        s = rnd_range(0, YRT_MS(100));
        CHECK(pd_ref(&d, s, rk, &ref, &o));
        CHECK(ytl_periodic_resolve(&d, &inf));
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        ytl_at(&q, s);
        rc = ytl_periodic(&q, 0, &d);
        CHECK_I(rc, s);
        CHECK_I(q.err, 0);
        CHECK_I(q.t, s);
        CHECK_I(q.prev_start, s);
        CHECK_I(q.prev_end, s);
        CHECK_I(ytl_anchor(&g_ptl, 1, T0, 0), 0);
        on = T0 + rnd_range(-YRT_MS(5), YRT_MS(5));
        for (k = 0; k < 300; k++) {
            int64_t per = rnd_int(4) ? (int64_t)pd_slots_ns[rnd_int(6)] : rnd_range(0, YRT_MS(20));
            int64_t rt = (d.wave == YTL_WAVE_SQUARE ? on + pd_lead(per) : on) - T0;
            ytl_frame f;
            float v, w;
            f.onset = on;
            f.period = per;
            f.index = k;
            CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
            (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
            w = ytl_value(&g_ptl, 0);
            if (memcmp(&v, &w, sizeof v) != 0) badb++;
            if (rt >= s) {
                float want = (float)pd_sample(&d, &ref, o, rt);
                double fm = pd_formula(&d, o, rt);
                double tol = d.wave == YTL_WAVE_SQUARE ? 0.0 : 2e-6 * (1.0 + fabs((double)d.hi) + fabs((double)d.lo));
                reads++;
                if (memcmp(&w, &want, sizeof w) != 0) {
                    if (!bad) fprintf(stderr, "  periodic trial %d frame %d: %.9g, repeat track %.9g\n", trial, k, (double)w, (double)want);
                    bad++;
                }
                if (fabs((double)w - fm) > tol) {
                    if (!badf) fprintf(stderr, "  periodic trial %d frame %d: %.9g, formula %.9g\n", trial, k, (double)w, fm);
                    badf++;
                }
            } else if (w != 0.0f) {
                bad++;   /* the block waits: the initial value */
            }
            on += rnd_range(YRT_US(100), YRT_MS(9));
            if (k == 150) on += rnd_range(0, YRT_S(30));   /* a jump of many cycles */
        }
    }
    CHECK_I(bad, 0);
    CHECK_I(badf, 0);
    CHECK_I(badb, 0);
    if (reads < 80000) fail_i(__LINE__, "periodic: too few reads past the start (vacuous)", reads, 80000);
}

/* 2. Finite cycles: the end, the value it holds, and the return value. */
static void test_periodic_cycles(void) {
    ytl_seq q;
    ytl_periodic_desc d;
    ytl_key rk[3];
    ytl_track ref = {0};
    int64_t s = YRT_MS(20), P = YRT_MS(100), end;
    float v;
    ytl_frame f;
    int w;
    for (w = 0; w < 2; w++) {
        int ph;
        for (ph = 0; ph < 3; ph++) {
            d = pd_time(w, P, 0.25f, 0.75f);
            d.cycles = 3;
            d.phase = ph * 3.14159265358979323846 / 2.0;
            CHECK(pd_ref(&d, s, rk, &ref, NULL));
            CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
            q = ytl_seq_on(&g_ptl, 1);
            ytl_at(&q, s);
            end = ytl_periodic(&q, 0, &d);
            CHECK_I(end, s + 3 * P);
            CHECK_I(q.prev_end, s + 3 * P);
            CHECK_I(q.t, s);
            CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
            f.period = 0;   /* no lead: the read is at the onset */
            f.index = 0;
            f.onset = end - 1;
            CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
            CHECK(v == (float)ytl_sample(&ref, end - 1));
            /* the end value holds: a square's value just before the end,
             * a sine's at the end */
            f.onset = end;
            CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
            CHECK(v == (float)ytl_sample(&ref, w == YTL_WAVE_SQUARE ? end - 1 : end));
            f.onset = end + YRT_S(100);
            CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
            CHECK(v == (float)ytl_sample(&ref, w == YTL_WAVE_SQUARE ? end - 1 : end));
            if (ph == 0) CHECK(v == (w == YTL_WAVE_SQUARE ? 0.25f : 0.75f));   /* lo, as a repeat ends; hi */
        }
    }
    /* a block that starts with a segment takes the old driver's value at
     * its start: a rewind before the start shows it, not the wave */
    {
        static const ytl_key ramp[2] = { { 0, 0.0f, YTL_EASE_LINEAR, 0, 0 }, { YRT_S(1), 1.0f, YTL_EASE_LINEAR, 0, 0 } };
        d = pd_time(YTL_WAVE_SQUARE, P, 0.25f, 0.75f);
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        CHECK_I(ytl_set_keys(&g_ptl, 0, 1, ramp, 2), 0);
        q = ytl_seq_on(&g_ptl, 1);
        ytl_at(&q, YRT_MS(500));
        (void)ytl_periodic(&q, 0, &d);
        CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
        f.period = 0;
        f.index = 0;
        f.onset = YRT_MS(400);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v) && v == 0.4f);   /* the ramp, while the block waits */
        (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
        f.onset = YRT_MS(520);
        (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
        CHECK(ytl_value(&g_ptl, 0) == 0.75f);
        CHECK_I(ytl_anchor(&g_ptl, 1, YRT_MS(600), 0), 0);   /* back to base time 0 */
        f.onset = YRT_MS(700);
        (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
        CHECK(ytl_value(&g_ptl, 0) == 0.5f);   /* the ramp's value at the start, held */
        f.onset = YRT_MS(1100);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v) && v == 0.75f);
    }
    /* frame-locked, the end is cycles x slots x slot_ns rounded once: on
     * the slot grid, not cycles x the rounded period (1000 cycles of
     * 1388888.4998 ns end 500 ns later than 1000 x 1388888) */
    {
        ytl_op o[2];
        int bad = -1;
        d = pd_frame(YTL_WAVE_SQUARE, 2, 694444.2499, 0.0f, 1.0f);
        d.cycles = 1000;
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        CHECK_I(ytl_periodic(&q, 0, &d), INT64_C(1388888500));
        memset(o, 0, sizeof o);
        o[0].op = YTL_OP_PERIODIC;
        o[0].periodic = d;
        o[1].op = YTL_OP_TO;   /* at the end: passes; 1 ns before: refused */
        o[1].tween.delay_ns = INT64_C(1388888499);
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        CHECK_I(ytl_check_ops(&g_ptl, 1, o, 2, &bad), YTL_ERR_ARG);
        o[1].tween.delay_ns = INT64_C(1388888500);
        CHECK_I(ytl_check_ops(&g_ptl, 1, o, 2, &bad), 0);
    }
    /* the end a table sees: THEN-like ops after a finite segment */
    {
        static const ytl_op ops[] = {
            YTL_PERIODIC(0, .period_ns = YRT_MS(50), .cycles = 4, .wave = YTL_WAVE_SQUARE, .lo = 0, .hi = 1),
            YTL_WAIT(YRT_MS(150)),
            YTL_TO(0, .to = 0.5f, .duration_ns = YRT_MS(10)),   /* before the end: refused */
        };
        int bad = -1;
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        CHECK_I(ytl_check_ops(&g_ptl, 1, ops, 3, &bad), YTL_ERR_ARG);
        CHECK_I(bad, 2);
        CHECK_I(ytl_check_ops(&g_ptl, 1, ops, 2, &bad), 0);
    }
}

/* 3. Opening and closing: by a STEP and a LINEAR zero-length tween, by a
 * tween with a duration, by keyframes and by another segment; the overlap
 * rule; the block's steppedness. */
static void test_periodic_close(void) {
    const double TS = 6944444.444444444;   /* 144 Hz */
    ytl_seq q;
    ytl_periodic_desc d = pd_frame(YTL_WAVE_SQUARE, 12, TS, 0.0f, 1.0f);
    ytl_periodic_info inf = {0};
    ytl_tween_desc u;
    ytl_frame f;
    float v;
    int64_t c, edge;
    int lin;
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.period_ns, 83333333);
    CHECK_I(inf.high_ns, 41666667);
    CHECK_F(inf.hz, 12.0, 1e-9);
    CHECK_F(inf.duty, 0.5, 0.0);
    for (lin = 0; lin < 2; lin++) {
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        CHECK_I(ytl_periodic(&q, 0, &d), 0);
        ytl_wait(&q, 10 * inf.period_ns + YRT_MS(3));
        c = q.t;
        memset(&u, 0, sizeof u);
        u.to = 0.25f;
        u.ease = lin ? YTL_EASE_LINEAR : YTL_EASE_STEP;
        CHECK_I(ytl_to(&q, 0, &u), c);
        CHECK_I(q.err, 0);
        CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
        f.period = (int64_t)TS;
        f.index = 0;
        /* 1 us before an edge at 5 cycles: a STEP block reads at the window
         * end and shows the edge; an onset-read block does not */
        edge = 5 * inf.period_ns + inf.high_ns;
        f.onset = edge - YRT_US(1);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == (lin ? 1.0f : 0.0f));
        f.onset = c - pd_lead(f.period) + 1;   /* the window reaches the close */
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == (lin ? 0.0f : 0.25f));      /* the onset is in the lo part */
        f.onset = c;
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == 0.25f);
        f.onset = c + YRT_S(60);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == 0.25f);
    }
    /* a tween with a duration starts from the wave's value at its start */
    {
        ytl_periodic_desc sd = pd_time(YTL_WAVE_SINE, YRT_MS(133), -0.5f, 0.5f);
        ytl_key rk[3];
        ytl_track ref = {0};
        float from;
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        ytl_wait(&q, YRT_MS(7));
        CHECK(pd_ref(&sd, q.t, rk, &ref, NULL));
        (void)ytl_periodic(&q, 0, &sd);
        ytl_wait(&q, YRT_MS(1234));
        c = q.t;
        from = (float)ytl_sample(&ref, c);
        memset(&u, 0, sizeof u);
        u.to = 1.0f;
        u.duration_ns = YRT_MS(100);
        CHECK_I(ytl_to(&q, 0, &u), c + YRT_MS(100));
        CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
        f.period = 0;
        f.onset = c - 1;
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == (float)ytl_sample(&ref, c - 1));
        f.onset = c;
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == from);
        f.onset = c + YRT_MS(50);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK_F(v, from + 0.5 * (1.0 - from), 1e-6);
        f.onset = c + YRT_MS(100);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == 1.0f);
    }
    /* keyframes close it; another segment closes it and starts from its
     * own phase */
    {
        ytl_periodic_desc a = pd_time(YTL_WAVE_SINE, YRT_MS(100), 0.0f, 1.0f);
        ytl_periodic_desc b = pd_time(YTL_WAVE_SQUARE, YRT_MS(40), 0.2f, 0.8f);
        ytl_key ra[3], rb[3];
        ytl_track ta, tb;
        static const float kv[2] = { 0.3f, 0.6f };
        static const int64_t kt[2] = { 0, YRT_MS(20) };
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        CHECK(pd_ref(&a, 0, ra, &ta, NULL));
        (void)ytl_periodic(&q, 0, &a);
        (void)ytl_periodic(&q, 1, &a);
        ytl_wait(&q, YRT_MS(250));
        CHECK(pd_ref(&b, q.t, rb, &tb, NULL));
        (void)ytl_periodic(&q, 0, &b);   /* closes channel 0's sine */
        CHECK_I(ytl_keyframes(&q, 1, kv, kt, 2, YTL_EASE_LINEAR), YRT_MS(270));
        CHECK_I(q.err, 0);
        CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
        f.period = 0;
        f.onset = YRT_MS(250) - 1;
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v) && v == (float)ytl_sample(&ta, f.onset));
        CHECK(ytl_value_at(&g_ptl, 1, &f, &v) && v == (float)ytl_sample(&ta, f.onset));
        f.onset = YRT_MS(250);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v) && v == 0.8f);
        CHECK(ytl_value_at(&g_ptl, 1, &f, &v) && v == 0.3f);
        f.onset = YRT_MS(250) + YRT_S(10) + YRT_MS(30);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v) && v == (float)ytl_sample(&tb, f.onset) && v == 0.2f);
        CHECK(ytl_value_at(&g_ptl, 1, &f, &v) && v == 0.6f);
    }
    /* the overlap rule: a segment before the end of the channel's previous
     * one is refused, at its end it is not; an open one ends at its start */
    {
        ytl_periodic_desc a = pd_time(YTL_WAVE_SQUARE, YRT_MS(10), 0.0f, 1.0f);
        memset(&u, 0, sizeof u);
        u.to = 1.0f;
        u.duration_ns = YRT_MS(30);
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        (void)ytl_to(&q, 0, &u);
        ytl_wait(&q, YRT_MS(29));
        CHECK_I(ytl_periodic(&q, 0, &a), YRT_MS(29));
        CHECK_I(q.err, YTL_ERR_ARG);
        CHECK_I(q.err_call, 2);
        q = ytl_seq_on(&g_ptl, 1);
        (void)ytl_to(&q, 0, &u);
        ytl_wait(&q, YRT_MS(30));
        a.cycles = 2;
        CHECK_I(ytl_periodic(&q, 0, &a), YRT_MS(50));
        ytl_wait(&q, YRT_MS(19));
        a.cycles = 0;
        (void)ytl_periodic(&q, 0, &a);
        CHECK_I(q.err, YTL_ERR_ARG);
        q = ytl_seq_on(&g_ptl, 1);
        (void)ytl_periodic(&q, 0, &a);
        (void)ytl_periodic(&q, 0, &a);   /* at the open one's start: it shows nothing */
        CHECK_I(q.err, 0);
    }
}

/* 4. The arena: a segment is folded whatever its length. */
static void test_periodic_arena(void) {
    ytl_periodic_desc s75 = pd_time(YTL_WAVE_SINE, 133333333, 0.0f, 1.0f);
    ytl_periodic_desc sq = pd_time(YTL_WAVE_SQUARE, 133333333, 0.0f, 1.0f);
    ytl_seq q;
    ytl_frame f;
    float v;
    /* 10 minutes at 7.5 Hz: 4500 cycles in 1 header, 3 keys (the first
     * the takeover's) and 4 curve slots */
    s75.cycles = 4500;
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 8, 2, NULL));
    q = ytl_seq_on(&g_ptl, 1);
    CHECK_I(ytl_periodic(&q, 0, &s75), INT64_C(4500) * 133333333);
    CHECK_I(q.err, 0);
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 7, 2, NULL));
    q = ytl_seq_on(&g_ptl, 1);
    (void)ytl_periodic(&q, 0, &s75);
    CHECK_I(q.err, YTL_ERR_FULL);
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 7, 2, NULL));
    q = ytl_seq_on(&g_ptl, 1);
    (void)ytl_periodic(&q, 0, &sq);
    CHECK_I(q.err, 0);
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 6, 2, NULL));
    q = ytl_seq_on(&g_ptl, 1);
    (void)ytl_periodic(&q, 0, &sq);
    CHECK_I(q.err, YTL_ERR_FULL);
    /* check_ops plans the same room (and one more copy of the block) */
    {
        ytl_op o[1];
        int bad = -1;
        memset(o, 0, sizeof o);
        o[0].op = YTL_OP_PERIODIC;
        o[0].periodic = sq;
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 13, 2, NULL));
        CHECK_I(ytl_check_ops(&g_ptl, 1, o, 1, &bad), YTL_ERR_FULL);
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 14, 2, NULL));
        CHECK_I(ytl_check_ops(&g_ptl, 1, o, 1, &bad), 0);
    }
    /* a later op on the channel counts the first segment's takeover key in
     * the block's size: 1 + 3 + 3 + 2 = 9, and a copy of it */
    {
        ytl_op o[2];
        ytl_seq q2;
        int bad = -1;
        memset(o, 0, sizeof o);
        o[0].op = YTL_OP_PERIODIC;
        o[0].periodic = sq;
        o[1].op = YTL_OP_TO;
        o[1].tween.ease = YTL_EASE_STEP;
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 17, 2, NULL));
        CHECK_I(ytl_check_ops(&g_ptl, 1, o, 2, &bad), YTL_ERR_FULL);
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, 18, 2, NULL));
        CHECK_I(ytl_check_ops(&g_ptl, 1, o, 2, &bad), 0);
        q2 = ytl_seq_on(&g_ptl, 1);
        CHECK_I(ytl_run(&q2, o, 2), 0);
    }
    (void)f;
    (void)v;
}

/* 5. A block's curve slots stop at 65,535: one more is FULL, not a
 * wrapped index. 21,845 squares of 3 slots fill it. */
#define PD_BIG 220000
#define PD_NSEG 21845
static ytl_key g_pbig[PD_BIG];
static ytl_op g_pops[PD_NSEG + 1];
static void test_periodic_curve_limit(void) {
    ytl_periodic_desc a = pd_time(YTL_WAVE_SQUARE, YRT_MS(10), 0.0f, 1.0f);
    ytl_tween_desc bz;
    ytl_seq q;
    ytl_frame f;
    float v;
    int i, bad = -1;
    a.cycles = 1;
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pbig, PD_BIG, 2, NULL));
    q = ytl_seq_on(&g_ptl, 1);
    for (i = 0; i < PD_NSEG; i++) {
        a.hi = (float)(i + 1);
        (void)ytl_periodic(&q, 0, &a);
        ytl_wait(&q, YRT_MS(10));
    }
    CHECK_I(q.err, 0);
    (void)ytl_periodic(&q, 0, &a);
    CHECK_I(q.err, YTL_ERR_FULL);
    CHECK_I(q.err_call, 2 * PD_NSEG);
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pbig, PD_BIG, 2, NULL));
    q = ytl_seq_on(&g_ptl, 1);
    for (i = 0; i < PD_NSEG; i++) {
        a.hi = (float)(i + 1);
        (void)ytl_periodic(&q, 0, &a);
        ytl_wait(&q, YRT_MS(10));
    }
    memset(&bz, 0, sizeof bz);
    bz.to = 1.0f;
    bz.duration_ns = YRT_MS(10);
    bz.ease = YTL_EASE_BEZIER;
    bz.curve.x1 = 0.4f;
    bz.curve.x2 = 0.6f;
    bz.curve.y2 = 1.0f;
    (void)ytl_to(&q, 0, &bz);
    CHECK_I(q.err, YTL_ERR_FULL);
    CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
    /* the last segment reads its own cycle, at curve index 65,532 */
    f.period = 0;
    f.index = 0;
    f.onset = (int64_t)(PD_NSEG - 1) * YRT_MS(10) + YRT_MS(1);
    CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
    CHECK(v == (float)PD_NSEG);
    f.onset = (int64_t)(PD_NSEG - 2) * YRT_MS(10) + YRT_MS(1);
    CHECK(ytl_value_at(&g_ptl, 0, &f, &v));
    CHECK(v == (float)(PD_NSEG - 1));
    /* the table form says the same, at the same op */
    memset(g_pops, 0, sizeof g_pops);
    a.cycles = 0;   /* each open segment is closed by the next, at its start */
    for (i = 0; i <= PD_NSEG; i++) {
        g_pops[i].op = YTL_OP_PERIODIC;
        g_pops[i].periodic = a;
    }
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pbig, PD_BIG, 2, NULL));
    CHECK_I(ytl_check_ops(&g_ptl, 1, g_pops, PD_NSEG + 1, &bad), YTL_ERR_FULL);
    CHECK_I(bad, PD_NSEG);
    CHECK_I(ytl_check_ops(&g_ptl, 1, g_pops, PD_NSEG, &bad), 0);
}

/* 6. The resolve: frame-locked rounding, the phase, the frequency, and
 * each refusal on every path. */
static void pd_refused(int line, const ytl_periodic_desc* d) {
    ytl_periodic_info inf = {0};
    ytl_op o[2];
    ytl_seq q;
    int bad = -1;
    memset(&inf, 0x5A, sizeof inf);
    if (ytl_periodic_resolve(d, &inf)) fail(line, "resolve passed a refused desc");
    memset(o, 0, sizeof o);
    o[0].op = YTL_OP_WAIT;
    o[0].t_ns = YRT_MS(1);
    o[1].op = YTL_OP_PERIODIC;
    o[1].periodic = *d;
    if (!seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL)) fail(line, "open");
    if (ytl_check_ops(&g_ptl, 1, o, 2, &bad) != YTL_ERR_ARG || bad != 1) fail(line, "check_ops passed a refused desc");
    q = ytl_seq_on(&g_ptl, 1);
    if (ytl_run(&q, o, 2) != YTL_ERR_ARG || q.err_call != 1) fail(line, "run passed a refused desc");
    q = ytl_seq_on(&g_ptl, 1);
    if (ytl_periodic(&q, 0, d) != 0 || q.err != YTL_ERR_ARG) fail(line, "ytl_periodic passed a refused desc");
}

static void test_periodic_resolve(void) {
    const double TS = 6944444.444444444, PI = 3.14159265358979323846;
    ytl_periodic_desc d;
    ytl_periodic_info inf = {0};
    /* 9 slots at duty 0.5: 5 at hi, ties up */
    d = pd_frame(YTL_WAVE_SQUARE, 9, TS, 0.0f, 1.0f);
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.period_ns, 62500000);
    CHECK_I(inf.high_ns, 34722222);
    CHECK_F(inf.duty, 5.0 / 9.0, 1e-15);
    CHECK_F(inf.hz, 16.0, 1e-9);
    CHECK_I(inf.phase_ns, 0);
    /* a phase of 0.3 cycle at 10 slots: 3 slots */
    d = pd_frame(YTL_WAVE_SQUARE, 10, TS, 0.0f, 1.0f);
    d.phase = 0.3 * 2.0 * PI;
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.phase_ns, 20833333);
    d.phase = 0.34 * 2.0 * PI;   /* 3.4 slots: 3 */
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.phase_ns, 20833333);
    d.phase = -0.05 * 2.0 * PI;   /* 9.5 slots: 10, which is 0 */
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.phase_ns, 0);
    d.duty = 0.25f;   /* 2.5 slots: 3 */
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.high_ns, 20833333);
    CHECK_F(inf.duty, 0.3, 1e-15);
    /* a frame-locked sine keeps its phase to the ns */
    d = pd_frame(YTL_WAVE_SINE, 10, TS, 0.0f, 1.0f);
    d.phase = 0.34 * 2.0 * PI;
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.phase_ns, 23611111);
    CHECK_I(inf.high_ns, 0);
    CHECK_F(inf.duty, 0.0, 0.0);
    /* time-locked */
    d = pd_time(YTL_WAVE_SQUARE, 133333333, 0.0f, 1.0f);
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.high_ns, 66666667);
    CHECK_F(inf.hz, 7.5000000187500, 1e-9);
    d.phase = PI;
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.phase_ns, 66666667);
    d.phase = -PI / 2.0;
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.phase_ns, 100000000);
    d.phase = 100.0 * PI + PI / 2.0;   /* whole cycles drop out */
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.phase_ns, 33333333);
    /* a square that starts at phase pi starts at lo */
    {
        ytl_seq q;
        ytl_frame f;
        float v;
        d = pd_time(YTL_WAVE_SQUARE, YRT_MS(100), 0.0f, 1.0f);
        d.phase = PI;
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        (void)ytl_periodic(&q, 0, &d);
        CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
        f.onset = 0;
        f.period = 0;
        f.index = 0;
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v) && v == 0.0f);
        f.onset = YRT_MS(50);
        CHECK(ytl_value_at(&g_ptl, 0, &f, &v) && v == 1.0f);
    }
    /* the bounds that pass */
    d = pd_time(YTL_WAVE_SQUARE, 2, 0.0f, 1.0f);
    CHECK(ytl_periodic_resolve(&d, &inf) && inf.high_ns == 1);
    d = pd_frame(YTL_WAVE_SINE, 2, 1.0, 0.0f, 1.0f);
    CHECK(ytl_periodic_resolve(&d, &inf) && inf.period_ns == 2);
    d = pd_frame(YTL_WAVE_SINE, INT32_MAX, 1e9, 0.0f, 1.0f);
    CHECK(ytl_periodic_resolve(&d, &inf) && inf.period_ns == INT64_C(2147483647000000000));
    CHECK(!ytl_periodic_resolve(NULL, &inf));
    CHECK(!ytl_periodic_resolve(&d, NULL));
    /* refusals */
    d = pd_time(YTL_WAVE_SQUARE, YRT_MS(100), 0.0f, 1.0f);
    { ytl_periodic_desc e = d; e.wave = 2; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.wave = -1; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.lo = (float)make_inf(); pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.hi = (float)make_nan(); pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.phase = make_inf(); pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.phase = make_nan(); pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.cycles = -1; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; pd_refused(__LINE__, &e); }          /* neither source */
    { ytl_periodic_desc e = d; e.period_ns = 1; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = -5; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = LIM62; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.slots = 4; e.slot_ns = TS; pd_refused(__LINE__, &e); }   /* both */
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 1; e.slot_ns = TS; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = -4; e.slot_ns = TS; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 4; e.slot_ns = 0.0; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 4; e.slot_ns = -TS; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 4; e.slot_ns = 1e9 + 1.0; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 4; e.slot_ns = make_nan(); pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 2; e.slot_ns = 0.5; pd_refused(__LINE__, &e); }   /* P = 1 */
    { ytl_periodic_desc e = d; e.duty = 1.0f; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.duty = -0.25f; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.duty = (float)make_nan(); pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 3; e.duty = 0.1f; pd_refused(__LINE__, &e); }        /* hi rounds to 0 */
    { ytl_periodic_desc e = d; e.period_ns = 3; e.duty = 0.9f; pd_refused(__LINE__, &e); }        /* to the period */
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 4; e.slot_ns = TS; e.duty = 0.1f; pd_refused(__LINE__, &e); }
    { ytl_periodic_desc e = d; e.period_ns = 0; e.slots = 4; e.slot_ns = TS; e.duty = 0.9f; pd_refused(__LINE__, &e); }
    /* a sine reads no duty */
    { ytl_periodic_desc e = d; e.wave = YTL_WAVE_SINE; e.duty = 7.0f; CHECK(ytl_periodic_resolve(&e, &inf)); }
    /* the range of the times: resolve passes, the call is refused */
    {
        ytl_seq q;
        ytl_periodic_desc e = d;
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
        q = ytl_seq_on(&g_ptl, 1);
        ytl_at(&q, LIM62 - YRT_MS(150));
        e.cycles = 1;
        (void)ytl_periodic(&q, 0, &e);
        CHECK_I(q.err, 0);
        q = ytl_seq_on(&g_ptl, 1);
        ytl_at(&q, LIM62 - YRT_MS(150));
        e.cycles = 2;
        (void)ytl_periodic(&q, 0, &e);
        CHECK_I(q.err, YTL_ERR_ARG);
        q = ytl_seq_on(&g_ptl, 1);
        ytl_at(&q, LIM62 - YRT_MS(50));   /* the cycle's end is past the range */
        e.cycles = 0;
        (void)ytl_periodic(&q, 0, &e);
        CHECK_I(q.err, YTL_ERR_ARG);
        q = ytl_seq_on(&g_ptl, 1);
        ytl_at(&q, -LIM62 + YRT_MS(10));
        e.phase = PI;                     /* the origin is before the range */
        (void)ytl_periodic(&q, 0, &e);
        CHECK_I(q.err, YTL_ERR_ARG);
        q = ytl_seq_on(&g_ptl, 1);
        (void)ytl_periodic(&q, 2, &e);    /* no such channel */
        CHECK_I(q.err, YTL_ERR_ARG);
        q = ytl_seq_on(&g_ptl, 1);
        (void)ytl_periodic(&q, 0, NULL);
        CHECK_I(q.err, YTL_ERR_ARG);
    }
}

/* 7. The STEP rule at slot rates: a frame-locked square's edges land on
 * their slots under 2 us of onset noise, at 60, 144 and 500 Hz frames
 * (through the evaluate) and at a 0.69 ms QUAD12X slot (through
 * ytl_value_at()). */
static void pd_slot_grid(int line, double ts, int N, float duty, int sub, int64_t k0, uint64_t seed) {
    ytl_periodic_desc d = pd_frame(YTL_WAVE_SQUARE, N, ts, 0.0f, 1.0f);
    ytl_periodic_info inf = {0};
    ytl_seq q;
    int64_t k, h, wrong = 0;
    int64_t base0 = (int64_t)floor((double)k0 * ts + 0.5);
    d.duty = duty;
    g_rng = seed;
    if (!ytl_periodic_resolve(&d, &inf)) { fail(line, "resolve"); return; }
    h = (int64_t)floor((double)(duty == 0.0f ? 0.5 : duty) * N + 0.5);
    if (!seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL)) { fail(line, "open"); return; }
    q = ytl_seq_on(&g_ptl, 1);
    ytl_at(&q, base0);
    (void)ytl_periodic(&q, 0, &d);
    (void)ytl_anchor(&g_ptl, 1, T0, 0);
    for (k = 0; k < 4000; k++) {
        ytl_frame f;
        float v;
        float want = k < k0 ? 0.0f : ((k - k0) % N) < h ? 1.0f : 0.0f;
        f.onset = T0 + (int64_t)floor((double)k * ts + 0.5) + rnd_range(-YRT_US(2), YRT_US(2));
        f.period = (int64_t)ts;
        f.index = k;
        if (sub) {
            if (!ytl_value_at(&g_ptl, 0, &f, &v)) v = -1.0f;
        } else {
            (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
            v = ytl_value(&g_ptl, 0);
        }
        if (v != want) wrong++;
    }
    if (wrong) fail_i(line, "slots off their frame-locked value", wrong, 0);
    if (fabs(inf.hz - 1e9 / (N * ts)) > 1e-12 * inf.hz) fail(line, "achieved frequency");
}

/* Reads on the slot grid never drift from the slot count: 2 slots per
 * cycle whose ns period rounds down by 0.4998 ns would slip a slot after
 * about 700,000 cycles if the fold used the rounded period. Slots up to
 * 10^8 (19 hours at 1440 Hz), in random order of size, dropped frames
 * included (each read stands alone). */
static void test_periodic_grid(void) {
    const double ts = 694444.2499;
    ytl_periodic_desc d = pd_frame(YTL_WAVE_SQUARE, 2, ts, 0.0f, 1.0f);
    ytl_periodic_info inf = {0};
    ytl_seq q;
    int i, wrong = 0;
    CHECK(ytl_periodic_resolve(&d, &inf));
    CHECK_I(inf.period_ns, 1388888);   /* 1388888.4998 rounded */
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, NULL));
    q = ytl_seq_on(&g_ptl, 1);
    (void)ytl_periodic(&q, 0, &d);
    CHECK_I(ytl_anchor(&g_ptl, 1, 0, 0), 0);
    g_rng = 4242;
    for (i = 0; i < 20000; i++) {
        int64_t k = i < 10000 ? rnd_range(0, 100000000) : rnd_range(1300000, 1500000);
        ytl_frame f;
        float v;
        f.onset = (int64_t)floor((double)k * ts + 0.5) + rnd_range(-YRT_US(2), YRT_US(2));
        f.period = (int64_t)ts;
        f.index = 0;
        if (!ytl_value_at(&g_ptl, 0, &f, &v) || v != (k % 2 == 0 ? 1.0f : 0.0f)) wrong++;
    }
    CHECK_I(wrong, 0);
}

static void test_periodic_slots(void) {
    test_periodic_grid();
    pd_slot_grid(__LINE__, 16666666.666666666, 6, 0.0f, 0, 3, 61);        /* 60 Hz, 10 Hz */
    pd_slot_grid(__LINE__, 16666667.0, 5, 0.0f, 0, 0, 62);                /* 12 Hz, 3 hi of 5 */
    pd_slot_grid(__LINE__, 6944444.444444444, 12, 0.0f, 0, 17, 63);       /* 144 Hz, 12 Hz */
    pd_slot_grid(__LINE__, 6944444.444444444, 9, 0.0f, 0, 1, 64);         /* 16 Hz, 5 of 9 */
    pd_slot_grid(__LINE__, 2000000.0, 40, 0.25f, 0, 7, 65);               /* 500 Hz, 12.5 Hz */
    pd_slot_grid(__LINE__, 2000000.0, 2, 0.0f, 0, 0, 66);                 /* 250 Hz */
    pd_slot_grid(__LINE__, 694444.44444444444, 96, 0.0f, 1, 31, 67);      /* QUAD12X 1440 Hz, 15 Hz */
    pd_slot_grid(__LINE__, 694444.44444444444, 7, 0.0f, 1, 5, 68);        /* 4 of 7 */
    pd_slot_grid(__LINE__, 4166666.6666666665, 8, 0.0f, 1, 2, 69);        /* QUAD4X 240 Hz */
    pd_slot_grid(__LINE__, 694448.1, 96, 0.0f, 1, 31, 70);                /* a measured, odd slot */
}

/* 8. ytl_value_at() against the evaluate: a timeline that evaluates each
 * input frame and reads its n slots with ytl_value_at(), and a twin that
 * evaluates every slot as a frame, show the same values on every track
 * channel; an event channel shows the last evaluate's value. */
enum { VA_NCH = 7, VA_EV = 5 };
static const float va_samp[8] = { 0.1f, 0.4f, 0.2f, 0.9f, 0.5f, 0.3f, 0.7f, 0.6f };
static void va_build(ytl_timeline* tl, ytl_event* st, ytl_key* ka, uint64_t seed) {
    static ytl_key k0[3], k2[3];
    static ytl_track t5;
    ytl_tween_desc tw;
    ytl_periodic_desc pd;
    ytl_seq q;
    int64_t a;
    g_rng = seed;
    (void)seq_open(tl, st, 64, ka, PD_KEYS, VA_NCH, NULL);
    a = rnd_range(YRT_MS(50), YRT_MS(300));
    /* 0: a ramp, then a waiting keep_velocity tween takes over */
    k0[0] = mkkey(0, 0.0f, YTL_EASE_LINEAR);
    k0[1] = mkkey(YRT_MS(400), 1.0f, YTL_EASE_QUAD_IN);
    k0[2] = mkkey(YRT_MS(900), -1.0f, YTL_EASE_LINEAR);
    (void)ytl_set_keys(tl, 0, 1, k0, 3);
    memset(&tw, 0, sizeof tw);
    tw.to = 0.3f;
    tw.duration_ns = YRT_MS(200);
    tw.start_ns = a + YRT_MS(37) + rnd_range(0, YRT_MS(3));
    tw.start_set = true;
    tw.keep_velocity = true;
    (void)ytl_tween(tl, 0, 1, &tw);
    /* 1: a sequence block waits while the old ramp runs, then takes over */
    (void)ytl_set_keys(tl, 1, 1, k0, 3);
    /* 2: a STEP track */
    k2[0] = mkkey(rnd_range(0, YRT_MS(30)), 0.0f, YTL_EASE_STEP);
    k2[1] = mkkey(a, 1.0f, YTL_EASE_STEP);
    k2[2] = mkkey(a + YRT_MS(100) + rnd_range(0, YRT_MS(3)), 0.5f, YTL_EASE_STEP);
    (void)ytl_set_keys(tl, 2, 1, k2, 3);
    /* 5: event-driven */
    (void)add1(tl, 1, a + YRT_MS(11), YTL_SET, VA_EV, 0.75f);
    (void)add1(tl, 1, a + YRT_MS(211), YTL_SET, VA_EV, 0.25f);
    /* 6: a sampled track */
    memset(&t5, 0, sizeof t5);
    t5.samples = va_samp;
    t5.n_samples = 8;
    t5.rate = 50;
    t5.t0_ns = YRT_MS(10);
    t5.interp = YTL_INTERP_LINEAR;
    (void)ytl_set_track(tl, 6, 1, &t5);
    q = ytl_seq_on(tl, 1);
    ytl_at(&q, a + YRT_MS(53) + rnd_range(0, YRT_MS(3)));
    memset(&tw, 0, sizeof tw);
    tw.to = 2.0f;
    tw.duration_ns = YRT_MS(150);
    tw.ease = YTL_EASE_COSINE;
    (void)ytl_to(&q, 1, &tw);
    /* 3: a square on slots, then a STEP untag; 4: a sine */
    q = ytl_seq_on(tl, 1);
    ytl_at(&q, rnd_range(0, YRT_MS(20)));
    pd = pd_frame(YTL_WAVE_SQUARE, 6 + rnd_int(10), 694444.44444444444 * (1.0 + 1e-6 * (double)(rnd_int(20) - 10)), 0.0f, 1.0f);
    (void)ytl_periodic(&q, 3, &pd);
    pd = pd_time(YTL_WAVE_SINE, rnd_range(YRT_MS(20), YRT_MS(90)), -1.0f, 1.0f);
    pd.phase = (double)rnd_int(628) / 100.0;
    (void)ytl_periodic(&q, 4, &pd);
    ytl_wait(&q, YRT_MS(400) + rnd_range(0, YRT_MS(5)));
    memset(&tw, 0, sizeof tw);
    tw.ease = YTL_EASE_STEP;
    tw.to = 0.5f;
    (void)ytl_to(&q, 3, &tw);
    if (q.err) fail_i(__LINE__, "value_at twin: build", q.err, 0);
}

static void test_value_at(void) {
    static ytl_timeline snap;
    static ytl_key ksnap[64];
    int trial, ch, bad_twin = 0, bad_pre = 0, bad_post = 0, bad_ev = 0, bad_const = 0;
    long compared = 0;
    for (trial = 0; trial < 120; trial++) {
        const int ns[4] = { 1, 2, 4, 12 };
        int n = ns[trial % 4], k, j;
        int64_t T = trial % 3 == 0 ? 8333333 : trial % 3 == 1 ? 16666667 : 6944444, on;
        va_build(&g_ptl, g_pst, g_pdk, 7000 + (uint64_t)trial);
        va_build(&g_ptl2, g_pst2, g_pdk2, 7000 + (uint64_t)trial);
        CHECK_I(ytl_anchor(&g_ptl, 1, T0, 0), 0);
        CHECK_I(ytl_anchor(&g_ptl2, 1, T0, 0), 0);
        on = T0 - YRT_MS(20) + rnd_range(0, YRT_MS(3));
        for (k = 0; k < 120; k++, on += T + rnd_range(-YRT_US(5), YRT_US(5))) {
            ytl_frame f;
            float pre[VA_NCH];
            f.onset = on;
            f.period = T;
            f.index = k;
            for (ch = 0; ch < VA_NCH; ch++) (void)ytl_value_at(&g_ptl, ch, &f, &pre[ch]);
            (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
            for (ch = 0; ch < VA_NCH; ch++) {
                float post;
                (void)ytl_value_at(&g_ptl, ch, &f, &post);
                if (memcmp(&post, &ytl_values(&g_ptl)[ch], sizeof post) != 0) bad_post++;
                if (ch != VA_EV && memcmp(&pre[ch], &post, sizeof post) != 0) bad_pre++;
            }
            memcpy(&snap, &g_ptl, sizeof snap);
            memcpy(ksnap, g_pdk, sizeof ksnap);
            for (j = 0; j < n; j++) {
                ytl_frame s;
                s.onset = on + (int64_t)j * T / n;
                s.period = T / n;
                s.index = 0;
                (void)ytl_evaluate(&g_ptl2, &s, NULL, 0);
                for (ch = 0; ch < VA_NCH; ch++) {
                    float v;
                    if (!ytl_value_at(&g_ptl, ch, &s, &v)) v = -99.0f;
                    if (ch == VA_EV) {
                        if (v != ytl_value(&g_ptl, VA_EV)) bad_ev++;
                        continue;
                    }
                    compared++;
                    if (memcmp(&v, &ytl_values(&g_ptl2)[ch], sizeof v) != 0) {
                        if (!bad_twin)
                            fprintf(stderr, "  value_at trial %d frame %d slot %d/%d ch %d: %.9g, twin %.9g\n", trial, k, j, n,
                                    ch, (double)v, (double)ytl_value(&g_ptl2, ch));
                        bad_twin++;
                    }
                }
            }
            if (memcmp(&snap, &g_ptl, TL_STATE) != 0 || memcmp(ksnap, g_pdk, sizeof ksnap) != 0) bad_const++;
        }
    }
    CHECK_I(bad_twin, 0);
    CHECK_I(bad_pre, 0);
    CHECK_I(bad_post, 0);
    CHECK_I(bad_ev, 0);
    CHECK_I(bad_const, 0);
    if (compared < 300000) fail_i(__LINE__, "value_at: too few slot reads (vacuous)", compared, 300000);
    /* the refusals, and what a stopped base and no driver give */
    {
        ytl_frame f;
        float v = 9.0f;
        f.onset = T0;
        f.period = P60;
        f.index = 0;
        va_build(&g_ptl, g_pst, g_pdk, 1);
        CHECK(!ytl_value_at(NULL, 0, &f, &v));
        CHECK(!ytl_value_at(&g_closed, 0, &f, &v));
        CHECK(!ytl_value_at(&g_ptl, -1, &f, &v));
        CHECK(!ytl_value_at(&g_ptl, VA_NCH, &f, &v));
        CHECK(!ytl_value_at(&g_ptl, 0, NULL, &v));
        CHECK(!ytl_value_at(&g_ptl, 0, &f, NULL));
        f.period = -1;
        CHECK(!ytl_value_at(&g_ptl, 0, &f, &v));
        CHECK(v == 9.0f);
        f.period = P60;
        CHECK_I(ytl_anchor(&g_ptl, 1, T0, 0), 0);
        f.onset = T0 + YRT_MS(200);
        (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
        CHECK_I(ytl_stop(&g_ptl, 1), 0);
        f.onset = T0 + YRT_MS(700);
        for (ch = 0; ch < VA_NCH; ch++) {
            CHECK(ytl_value_at(&g_ptl, ch, &f, &v));
            CHECK(memcmp(&v, &ytl_values(&g_ptl)[ch], sizeof v) == 0);
        }
        {
            float init[2] = { 0.125f, -3.0f };
            CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 2, init));
            CHECK(ytl_value_at(&g_ptl, 1, &f, &v) && v == -3.0f);
        }
    }
}

/* 9. Tables of PERIODIC, TO, THEN and WAIT on two channels against a model
 * written here: the check, the run and the calls agree on the error and
 * its op, and the run and the calls on every value at every slot, as the
 * model gives it from repeat tracks and two-key tracks. */
enum { PM_OPS = 10, PM_NCH = 2, PM_SEG = 16 };
typedef struct pm_seg {
    int kind;            /* 0 tween, 1 periodic */
    int64_t s, e;        /* e: the end; an open segment's is its start */
    int open;
    float endv;
    ytl_key k[3];        /* a tween's 2 keys or the repeat track's */
    ytl_track tr;
    int step;
    int fromset;         /* a tween with from_set */
    ytl_periodic_desc d; /* a periodic segment's desc and origin */
    int64_t o;
} pm_seg;
static ytl_op pm_ops[PM_OPS];
static pm_seg pm_sg[PM_NCH][PM_SEG];
static int pm_n[PM_NCH];
static long pm_stat_ok, pm_stat_arg, pm_stat_pd, pm_stat_open, pm_stat_skip;

static float pm_at(const pm_seg* g, int64_t t) {
    if (!g->kind) return t >= g->e ? g->k[1].value : (float)ytl_sample(&g->tr, t);
    if (!g->open && t >= g->e) return g->endv;
    return (float)pd_sample(&g->d, &g->tr, g->o, t);
}

/* The value channel ch shows at slot (onset, period) of a base anchored at
 * T0 with rate 1. */
static float pm_value(int ch, int64_t onset, int64_t period, float init) {
    int i, step = 1, last = -1;
    int64_t t;
    for (i = 0; i < pm_n[ch]; i++) step &= pm_sg[ch][i].step;
    t = (step ? onset + pd_lead(period) : onset) - T0;
    for (i = 0; i < pm_n[ch]; i++) if (pm_sg[ch][i].s <= t) last = i;
    /* an open segment that is not last is closed by the next, which
     * starts later than t here */
    return last < 0 ? init : pm_at(&pm_sg[ch][last], t);
}

/* The limit SLOTS names: a slot before the start of a STEP block that the
 * frame's evaluate took over shows what the block shows before its start,
 * here a first tween's from, not the old driver's value. */
static int pm_skip(int ch, int64_t slot_on, int64_t slot_per, int64_t reach) {
    int i, step = 1;
    int64_t s0;
    if (pm_n[ch] == 0 || !pm_sg[ch][0].fromset) return 0;
    for (i = 0; i < pm_n[ch]; i++) step &= pm_sg[ch][i].step;
    s0 = pm_sg[ch][0].s;
    return step && slot_on + pd_lead(slot_per) - T0 < s0 && reach - T0 >= s0;
}

static void pm_gen(int n) {
    int i;
    memset(pm_ops, 0, sizeof pm_ops);
    for (i = 0; i < n; i++) {
        ytl_op* o = &pm_ops[i];
        int r = rnd_int(10);
        o->ch = rnd_int(PM_NCH);
        if (r < 4) {
            o->op = YTL_OP_PERIODIC;
            o->periodic = pd_random();
            o->periodic.cycles = rnd_int(2) ? 0 : 1 + rnd_int(4);
            if (rnd_int(2)) o->periodic.period_ns = o->periodic.slots ? 0 : rnd_range(YRT_MS(5), YRT_MS(60));
            if (!rnd_int(12)) o->periodic.duty = 1.5f;   /* refused */
            if (!rnd_int(12)) o->periodic.slots = 1;     /* refused */
        } else if (r < 7) {
            static const int eases[3] = { YTL_EASE_LINEAR, YTL_EASE_STEP, YTL_EASE_COSINE };
            o->op = rnd_int(2) ? YTL_OP_TO : YTL_OP_THEN;
            o->tween.to = (float)rnd_int(9) / 4.0f - 1.0f;
            o->tween.duration_ns = rnd_int(3) ? rnd_range(0, YRT_MS(120)) : 0;
            o->tween.ease = eases[rnd_int(3)];
            if (rnd_int(4) == 0) o->tween.delay_ns = rnd_range(-YRT_MS(30), YRT_MS(30));
            if (rnd_int(4) == 0) { o->tween.from_set = true; o->tween.from = (float)rnd_int(5) / 4.0f; }
        } else {
            o->op = YTL_OP_WAIT;
            o->t_ns = rnd_range(0, YRT_MS(150));
        }
    }
}

/* Returns 0 or the error, *bad the op; fills pm_sg. */
static int pm_model(int n, const float* init, int* bad) {
    int i;
    int64_t t = 0;
    memset(pm_n, 0, sizeof pm_n);
    *bad = -1;
    for (i = 0; i < n; i++) {
        const ytl_op* o = &pm_ops[i];
        int ch = o->ch;
        pm_seg* prev = pm_n[ch] ? &pm_sg[ch][pm_n[ch] - 1] : NULL;
        pm_seg* g;
        int64_t s;
        float from;
        if (o->op == YTL_OP_WAIT) { t += o->t_ns; continue; }
        s = o->op == YTL_OP_PERIODIC ? t : t + o->tween.delay_ns;
        if (prev && s < prev->e) { *bad = i; return YTL_ERR_ARG; }
        from = prev ? (prev->kind == 1 && prev->open ? pm_at(prev, s) : prev->kind ? prev->endv : prev->k[1].value)
                    : init[ch];
        if (pm_n[ch] == PM_SEG) { *bad = i; return -1000; }
        g = &pm_sg[ch][pm_n[ch]];
        memset(g, 0, sizeof *g);
        g->s = s;
        if (o->op == YTL_OP_PERIODIC) {
            ytl_periodic_info inf = {0};
            if (!ytl_periodic_resolve(&o->periodic, &inf)) { *bad = i; return YTL_ERR_ARG; }
            if (!pd_ref(&o->periodic, s, g->k, &g->tr, &g->o)) { *bad = i; return YTL_ERR_ARG; }
            g->d = o->periodic;
            g->kind = 1;
            g->open = o->periodic.cycles == 0;
            /* frame-locked, the span is rounded once, on the slot grid */
            g->e = g->open ? s
                 : o->periodic.slots ? s + (int64_t)((double)o->periodic.cycles * o->periodic.slots * o->periodic.slot_ns + 0.5)
                                     : s + (int64_t)o->periodic.cycles * inf.period_ns;
            g->step = o->periodic.wave == YTL_WAVE_SQUARE;
            g->tr.keys = g->k;
            if (!g->open) g->endv = (float)pd_sample(&g->d, &g->tr, g->o, g->step ? g->e - 1 : g->e);
        } else {
            if (o->tween.from_set) from = o->tween.from;
            g->kind = 0;
            g->e = s + o->tween.duration_ns;
            g->k[0] = mkkey(s, from, o->tween.ease);
            g->k[1] = mkkey(g->e, o->tween.to, YTL_EASE_LINEAR);
            g->tr.keys = g->k;
            g->tr.n_keys = 2;
            g->step = o->tween.ease == YTL_EASE_STEP;
            g->fromset = o->tween.from_set;
            if (o->op == YTL_OP_THEN) t = g->e;
        }
        pm_n[ch]++;
    }
    return 0;
}

static void pm_calls(ytl_seq* q, int n) {
    int i;
    for (i = 0; i < n; i++) {
        const ytl_op* o = &pm_ops[i];
        switch (o->op) {
        case YTL_OP_WAIT: ytl_wait(q, o->t_ns); break;
        case YTL_OP_TO: (void)ytl_to(q, o->ch, &o->tween); break;
        case YTL_OP_THEN: ytl_then(q, o->ch, &o->tween); break;
        case YTL_OP_PERIODIC: (void)ytl_periodic(q, o->ch, &o->periodic); break;
        default: break;
        }
    }
}

static void test_periodic_model(void) {
    static ytl_timeline snap;
    static ytl_timeline tlc;
    static ytl_key kc[PD_KEYS];
    static ytl_event stc[64];
    int trial, bad_err = 0, bad_vals = 0, bad_run = 0;
    for (trial = 0; trial < 1500; trial++) {
        float init[PM_NCH];
        int n, want, wbad, rc, bad = -1, k, ch, i;
        ytl_seq qr, qc;
        int64_t on, reach;
        g_rng = 83000 + (uint64_t)trial;
        n = 2 + rnd_int(PM_OPS - 1);
        for (ch = 0; ch < PM_NCH; ch++) init[ch] = (float)rnd_int(8) / 4.0f - 1.0f;
        pm_gen(n);
        want = pm_model(n, init, &wbad);
        if (want < -99) continue;
        if (want == 0) pm_stat_ok++;
        else pm_stat_arg++;
        for (i = 0; i < n; i++) if (pm_ops[i].op == YTL_OP_PERIODIC && (want == 0 || i < wbad)) {
            pm_stat_pd++;
            pm_stat_open += pm_ops[i].periodic.cycles == 0;
        }
        CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, PM_NCH, init));
        CHECK(seq_open(&tlc, stc, 64, kc, PD_KEYS, PM_NCH, init));
        rc = ytl_check_ops(&g_ptl, 1, pm_ops, n, &bad);
        if (rc != want || (want != 0 && bad != wbad)) {
            if (!bad_err) fprintf(stderr, "  periodic model trial %d: check_ops %d at %d, model %d at %d\n", trial, rc, bad, want, wbad);
            bad_err++;
        }
        qr = ytl_seq_on(&g_ptl, 1);
        memcpy(&snap, &g_ptl, sizeof snap);
        rc = ytl_run(&qr, pm_ops, n);
        if (rc != want || (want != 0 && (qr.err_call != wbad || memcmp(&snap, &g_ptl, TL_STATE) != 0))) bad_run++;
        qc = ytl_seq_on(&tlc, 1);
        pm_calls(&qc, n);
        if (qc.err != want || (want != 0 && qc.err_call != wbad)) {
            if (!bad_err) fprintf(stderr, "  periodic model trial %d: calls %d at %d, model %d at %d\n", trial, qc.err, qc.err_call, want, wbad);
            bad_err++;
        }
        if (want != 0) continue;
        CHECK_I(ytl_anchor(&g_ptl, 1, T0, 0), 0);
        CHECK_I(ytl_anchor(&tlc, 1, T0, 0), 0);
        on = T0 - YRT_MS(10);
        reach = INT64_MIN;
        for (k = 0; k < 150; k++) {
            int64_t T = (int64_t)pd_slots_ns[rnd_int(6)], j, nsub = 1 + rnd_int(4);
            ytl_frame f;
            f.onset = on;
            f.period = T;
            f.index = k;
            (void)ytl_evaluate(&g_ptl, &f, NULL, 0);
            (void)ytl_evaluate(&tlc, &f, NULL, 0);
            if (on + pd_lead(T) > reach) reach = on + pd_lead(T);
            for (ch = 0; ch < PM_NCH; ch++) {
                float w = pm_value(ch, on, T, init[ch]);
                if (pm_skip(ch, on, T, reach)) pm_stat_skip++;
                else if (ytl_value(&g_ptl, ch) != w || ytl_value(&tlc, ch) != w) {
                    if (!bad_vals)
                        fprintf(stderr, "  periodic model trial %d frame %d ch %d: run %.9g calls %.9g model %.9g\n", trial, k,
                                ch, (double)ytl_value(&g_ptl, ch), (double)ytl_value(&tlc, ch), (double)w);
                    bad_vals++;
                }
                for (j = 1; j < nsub; j++) {
                    ytl_frame s;
                    float v;
                    s.onset = on + j * T / nsub;
                    s.period = T / nsub;
                    s.index = 0;
                    (void)ytl_value_at(&g_ptl, ch, &s, &v);
                    if (pm_skip(ch, s.onset, s.period, reach)) {
                        pm_stat_skip++;
                        continue;
                    }
                    if (v != pm_value(ch, s.onset, s.period, init[ch])) {
                        if (!bad_vals) fprintf(stderr, "  periodic model trial %d frame %d slot %d ch %d: %.9g, model %.9g\n", trial, k, (int)j, ch, (double)v, (double)pm_value(ch, s.onset, s.period, init[ch]));
                        bad_vals++;
                    }
                }
            }
            on += rnd_range(YRT_US(300), YRT_MS(12));
        }
    }
    CHECK_I(bad_err, 0);
    CHECK_I(bad_run, 0);
    CHECK_I(bad_vals, 0);
    if (pm_stat_ok < 300 || pm_stat_arg < 200 || pm_stat_pd < 1500 || pm_stat_open < 600)
        fail_i(__LINE__, "periodic model: too few clean tables, refusals or segments (vacuous)", pm_stat_ok, 300);
    printf("timeline_test: periodic model: %ld clean tables, %ld refused, %ld segments (%ld open), %ld slots "
           "skipped (SLOTS's limit)\n", pm_stat_ok, pm_stat_arg, pm_stat_pd, pm_stat_open, pm_stat_skip);
}

/* 10. The op form: YTL_PERIODIC() in a static table gives the calls' bytes. */
static void test_periodic_ops(void) {
    static const ytl_op trial[] = {
        YTL_ON(0),
        YTL_PERIODIC(1, .slot_ns = 6944444.444444444, .slots = 12, .wave = YTL_WAVE_SQUARE, .lo = 0.0f, .hi = 1.0f),
        YTL_PERIODIC(2, .period_ns = 133333333, .phase = 1.5, .wave = YTL_WAVE_SINE, .lo = -0.5f, .hi = 0.5f),
        YTL_TRIGGER(20),
        YTL_WAIT(YRT_S(10)),
        YTL_TO(1, .to = 0.0f, .ease = YTL_EASE_STEP),
        YTL_TO(2, .to = 0.0f, .duration_ns = YRT_MS(100)),
    };
    ytl_seq q;
    ytl_periodic_desc a = pd_frame(YTL_WAVE_SQUARE, 12, 6944444.444444444, 0.0f, 1.0f);
    ytl_periodic_desc b = pd_time(YTL_WAVE_SINE, 133333333, -0.5f, 0.5f);
    ytl_tween_desc u;
    int bad = -1;
    b.phase = 1.5;
    CHECK(seq_open(&g_ptl, g_pst, 64, g_pdk, PD_KEYS, 3, NULL));
    CHECK(seq_open(&g_ptl2, g_pst2, 64, g_pdk2, PD_KEYS, 3, NULL));
    CHECK_I(ytl_check_ops(&g_ptl, 1, trial, YTL_COUNT(trial), &bad), 0);
    q = ytl_seq_on(&g_ptl, 1);
    CHECK_I(ytl_run(&q, trial, YTL_COUNT(trial)), 0);
    q = ytl_seq_on(&g_ptl2, 1);
    ytl_on(&q, 0);
    (void)ytl_periodic(&q, 1, &a);
    (void)ytl_periodic(&q, 2, &b);
    ytl_trigger(&q, 20);
    ytl_wait(&q, YRT_S(10));
    memset(&u, 0, sizeof u);
    u.ease = YTL_EASE_STEP;
    (void)ytl_to(&q, 1, &u);
    u.ease = YTL_EASE_LINEAR;
    u.duration_ns = YRT_MS(100);
    (void)ytl_to(&q, 2, &u);
    CHECK_I(q.err, 0);
    CHECK(memcmp(g_pdk, g_pdk2, sizeof g_pdk) == 0);
    CHECK(memcmp(g_pst, g_pst2, sizeof g_pst) == 0);
    CHECK_I(sizeof(ytl_op), 144);
}

static void test_periodic(void) {
    test_periodic_sample();
    test_periodic_cycles();
    test_periodic_close();
    test_periodic_arena();
    test_periodic_curve_limit();
    test_periodic_resolve();
    test_periodic_slots();
    test_value_at();
    test_periodic_model();
    test_periodic_ops();
}
