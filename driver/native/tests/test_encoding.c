/*
 * test_encoding.c - pure encode/decode against hand-derived datasheet values.
 *
 * RULE (T02): every expected value in this file is derived directly from
 * SBAS444E by hand and written as a literal, with the arithmetic shown.  No
 * expectation is computed by calling the production encoder, so a wrong
 * encoder cannot make its own tests agree with it.
 *
 * Field weights used throughout, from Figure 8-5:
 *   OS        bit 15        -> 0x8000
 *   MUX[2:0]  bits 14:12    -> value << 12
 *   PGA[2:0]  bits 11:9     -> value << 9
 *   MODE      bit 8         -> 0x0100
 *   DR[2:0]   bits 7:5      -> value << 5
 *   COMP_MODE bit 4         -> 0x0010
 *   COMP_POL  bit 3         -> 0x0008
 *   COMP_LAT  bit 2         -> 0x0004
 *   COMP_QUE  bits 1:0      -> value
 */

#include "test_harness.h"

#include "ads1115.h"

/* The bench profile of moduleate.md section 3, expressed field by field.
 * MUX is supplied per test. */
static ads1115_config_t bench_config(ads1115_channel_t channel)
{
    ads1115_config_t cfg;
    cfg.channel = channel;
    cfg.pga = ADS1115_PGA_4_096V;
    cfg.mode = ADS1115_MODE_SINGLE_SHOT;
    cfg.rate = ADS1115_DR_128SPS;
    cfg.comp_mode = ADS1115_COMP_MODE_TRADITIONAL;
    cfg.comp_pol = ADS1115_COMP_POL_ACTIVE_LOW;
    cfg.comp_lat = ADS1115_COMP_LAT_NONLATCHING;
    cfg.comp_que = ADS1115_COMP_QUE_DISABLE;
    return cfg;
}

/* ---------------------------------------------------------------- */

static void test_reset_value_reconstruction(void)
{
    /* Table 8-3 reset column, ADS1115 (Figure 8-5):
     *   OS=1        0x8000
     *   MUX=000b    0x0000
     *   PGA=010b    0x0400
     *   MODE=1      0x0100
     *   DR=100b     0x0080
     *   COMP_MODE=0 0x0000
     *   COMP_POL=0  0x0000
     *   COMP_LAT=0  0x0000
     *   COMP_QUE=11b 0x0003
     *   sum          0x8583
     * which is the reset value printed in the section 8.1.3 heading.  This
     * agreement is an independent check that the field weights above are
     * read correctly. */
    CHECK_EQ_U(0x8000u + 0x0000u + 0x0400u + 0x0100u + 0x0080u + 0x0003u,
               0x8583u);
    CHECK_EQ_U(ADS1115_CONFIG_RESET, 0x8583u);

    /* Bit 15 is the only status-containing bit on the ADS1115, so everything
     * below it must read back as written. */
    CHECK_EQ_U(ADS1115_CONFIG_STABLE_MASK, 0x7FFFu);
}

static void test_channel_field(void)
{
    /* Bench profile fixed part: PGA=001b (0x0200), MODE=1 (0x0100),
     * DR=100b (0x0080), COMP_QUE=11b (0x0003) -> 0x0383.
     * Table 8-3 single-ended MUX: AIN0 100b, AIN1 101b, AIN2 110b, AIN3 111b. */
    static const uint16_t expected[4] = {
        0x4383u, /* 0x4000 | 0x0383 */
        0x5383u, /* 0x5000 | 0x0383 */
        0x6383u, /* 0x6000 | 0x0383 */
        0x7383u  /* 0x7000 | 0x0383 */
    };
    int i;

    for (i = 0; i < 4; i++) {
        ads1115_config_t cfg = bench_config((ads1115_channel_t)i);
        uint16_t raw = 0xFFFFu;
        CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_OK);
        CHECK_EQ_U(raw, expected[i]);
        /* OS must not be set by a plain configuration encode. */
        CHECK_EQ_U(raw & 0x8000u, 0x0000u);
    }

    /* The four channel words must be mutually distinct, which is what makes a
     * wrong-channel firmware regression observable at all
     * (moduleate.md section 6). */
    CHECK(expected[0] != expected[1] && expected[1] != expected[2] &&
          expected[2] != expected[3] && expected[0] != expected[3]);
}

static void test_pga_field(void)
{
    /* AIN0 (0x4000), MODE=1 (0x0100), DR=100b (0x0080), QUE=11b (0x0003)
     * -> 0x4183 fixed part, plus PGA<<9. */
    static const uint16_t expected[6] = {
        0x4183u, /* PGA 000b  +-6.144 V */
        0x4383u, /* PGA 001b  +-4.096 V */
        0x4583u, /* PGA 010b  +-2.048 V */
        0x4783u, /* PGA 011b  +-1.024 V */
        0x4983u, /* PGA 100b  +-0.512 V */
        0x4B83u  /* PGA 101b  +-0.256 V */
    };
    int i;

    for (i = 0; i < 6; i++) {
        ads1115_config_t cfg = bench_config(ADS1115_CH_AIN0);
        uint16_t raw = 0xFFFFu;
        cfg.pga = (ads1115_pga_t)i;
        CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_OK);
        CHECK_EQ_U(raw, expected[i]);
    }
}

static void test_data_rate_field(void)
{
    /* AIN0 (0x4000), PGA=001b (0x0200), MODE=1 (0x0100), QUE=11b (0x0003)
     * -> 0x4303 fixed part, plus DR<<5.  All eight settings of Table 8-3,
     * because bench qualification exercises every rate. */
    static const uint16_t expected[8] = {
        0x4303u, /* 000b   8 SPS */
        0x4323u, /* 001b  16 SPS */
        0x4343u, /* 010b  32 SPS */
        0x4363u, /* 011b  64 SPS */
        0x4383u, /* 100b 128 SPS */
        0x43A3u, /* 101b 250 SPS */
        0x43C3u, /* 110b 475 SPS */
        0x43E3u  /* 111b 860 SPS */
    };
    static const uint16_t sps[8] = {8, 16, 32, 64, 128, 250, 475, 860};
    int i;

    for (i = 0; i < 8; i++) {
        ads1115_config_t cfg = bench_config(ADS1115_CH_AIN0);
        uint16_t raw = 0xFFFFu;
        uint16_t rate_sps = 0u;
        cfg.rate = (ads1115_rate_t)i;
        CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_OK);
        CHECK_EQ_U(raw, expected[i]);
        CHECK_STATUS(ads1115_rate_sps((ads1115_rate_t)i, &rate_sps), ADS1115_OK);
        CHECK_EQ_U(rate_sps, sps[i]);
    }
}

static void test_mode_and_comparator_fields(void)
{
    ads1115_config_t cfg;
    uint16_t raw = 0xFFFFu;

    /* Continuous mode, AIN2, PGA 001b, 860 SPS, comparator asserting after
     * one conversion, traditional/active-low/non-latching:
     *   MUX 110b     0x6000
     *   PGA 001b     0x0200
     *   MODE 0       0x0000
     *   DR  111b     0x00E0
     *   COMP_QUE 00b 0x0000
     *   sum          0x62E0 */
    cfg = bench_config(ADS1115_CH_AIN2);
    cfg.mode = ADS1115_MODE_CONTINUOUS;
    cfg.rate = ADS1115_DR_860SPS;
    cfg.comp_que = ADS1115_COMP_QUE_1;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_OK);
    CHECK_EQ_U(raw, 0x62E0u);

    /* Every comparator modifier set, AIN0, PGA 001b, single-shot, 128 SPS:
     *   0x4000 | 0x0200 | 0x0100 | 0x0080          = 0x4380
     *   COMP_MODE window 0x0010
     *   COMP_POL  high   0x0008
     *   COMP_LAT  latch  0x0004
     *   COMP_QUE  00b    0x0000
     *   sum                                         = 0x439C */
    cfg = bench_config(ADS1115_CH_AIN0);
    cfg.comp_mode = ADS1115_COMP_MODE_WINDOW;
    cfg.comp_pol = ADS1115_COMP_POL_ACTIVE_HIGH;
    cfg.comp_lat = ADS1115_COMP_LAT_LATCHING;
    cfg.comp_que = ADS1115_COMP_QUE_1;
    raw = 0xFFFFu;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_OK);
    CHECK_EQ_U(raw, 0x439Cu);

    /* COMP_QUE encodings 00b/01b/10b/11b are bits 1:0 verbatim. */
    cfg = bench_config(ADS1115_CH_AIN0);
    cfg.comp_que = ADS1115_COMP_QUE_2;
    raw = 0xFFFFu;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_OK);
    CHECK_EQ_U(raw, 0x4381u);
    cfg.comp_que = ADS1115_COMP_QUE_4;
    raw = 0xFFFFu;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_OK);
    CHECK_EQ_U(raw, 0x4382u);
}

static void test_decode_config(void)
{
    ads1115_config_t cfg;

    /* 0xC383 is the AIN0 bench word with OS set (a start-conversion write).
     * Decoding must ignore OS and recover the same fields. */
    CHECK_STATUS(ads1115_decode_config(0xC383u, &cfg), ADS1115_OK);
    CHECK_EQ(cfg.channel, ADS1115_CH_AIN0);
    CHECK_EQ(cfg.pga, ADS1115_PGA_4_096V);
    CHECK_EQ(cfg.mode, ADS1115_MODE_SINGLE_SHOT);
    CHECK_EQ(cfg.rate, ADS1115_DR_128SPS);
    CHECK_EQ(cfg.comp_mode, ADS1115_COMP_MODE_TRADITIONAL);
    CHECK_EQ(cfg.comp_pol, ADS1115_COMP_POL_ACTIVE_LOW);
    CHECK_EQ(cfg.comp_lat, ADS1115_COMP_LAT_NONLATCHING);
    CHECK_EQ(cfg.comp_que, ADS1115_COMP_QUE_DISABLE);

    /* 0x62E0: continuous, AIN2, 860 SPS, queue after one conversion. */
    CHECK_STATUS(ads1115_decode_config(0x62E0u, &cfg), ADS1115_OK);
    CHECK_EQ(cfg.channel, ADS1115_CH_AIN2);
    CHECK_EQ(cfg.mode, ADS1115_MODE_CONTINUOUS);
    CHECK_EQ(cfg.rate, ADS1115_DR_860SPS);
    CHECK_EQ(cfg.comp_que, ADS1115_COMP_QUE_1);

    /* 0x439C: every comparator modifier set. */
    CHECK_STATUS(ads1115_decode_config(0x439Cu, &cfg), ADS1115_OK);
    CHECK_EQ(cfg.comp_mode, ADS1115_COMP_MODE_WINDOW);
    CHECK_EQ(cfg.comp_pol, ADS1115_COMP_POL_ACTIVE_HIGH);
    CHECK_EQ(cfg.comp_lat, ADS1115_COMP_LAT_LATCHING);

    /* The device reset word 0x8583 has MUX 000b, a differential pair, which
     * this core does not represent.  It must be reported, not coerced to
     * AIN0.  This is the state a freshly powered device is actually in
     * (section 7.4.1), so the behaviour matters. */
    CHECK_STATUS(ads1115_decode_config(ADS1115_CONFIG_RESET, &cfg),
                 ADS1115_ERR_UNSUPPORTED);

    /* MUX 001b/010b/011b are the other differential pairs. */
    CHECK_STATUS(ads1115_decode_config(0x1383u, &cfg), ADS1115_ERR_UNSUPPORTED);
    CHECK_STATUS(ads1115_decode_config(0x2383u, &cfg), ADS1115_ERR_UNSUPPORTED);
    CHECK_STATUS(ads1115_decode_config(0x3383u, &cfg), ADS1115_ERR_UNSUPPORTED);

    /* PGA 110b (0x0C00) and 111b (0x0E00) are duplicate +-0.256 V encodings
     * that the enum does not offer. */
    CHECK_STATUS(ads1115_decode_config((uint16_t)(0x4000u | 0x0C00u | 0x0183u),
                                       &cfg),
                 ADS1115_ERR_UNSUPPORTED);
    CHECK_STATUS(ads1115_decode_config((uint16_t)(0x4000u | 0x0E00u | 0x0183u),
                                       &cfg),
                 ADS1115_ERR_UNSUPPORTED);
}

static void test_encode_decode_round_trip(void)
{
    /* Every representable combination must survive encode -> decode.
     * 4 channels x 6 gains x 2 modes x 8 rates x 2 x 2 x 2 x 4 = 12288. */
    int ch, pga, mode, rate, cm, cp, cl, que;
    unsigned long checked = 0;
    int mismatches = 0;

    for (ch = 0; ch < 4; ch++) {
        for (pga = 0; pga < 6; pga++) {
            for (mode = 0; mode < 2; mode++) {
                for (rate = 0; rate < 8; rate++) {
                    for (cm = 0; cm < 2; cm++) {
                        for (cp = 0; cp < 2; cp++) {
                            for (cl = 0; cl < 2; cl++) {
                                for (que = 0; que < 4; que++) {
                                    ads1115_config_t in;
                                    ads1115_config_t out;
                                    uint16_t raw = 0u;

                                    in.channel = (ads1115_channel_t)ch;
                                    in.pga = (ads1115_pga_t)pga;
                                    in.mode = (ads1115_mode_t)mode;
                                    in.rate = (ads1115_rate_t)rate;
                                    in.comp_mode = (ads1115_comp_mode_t)cm;
                                    in.comp_pol = (ads1115_comp_pol_t)cp;
                                    in.comp_lat = (ads1115_comp_lat_t)cl;
                                    in.comp_que = (ads1115_comp_que_t)que;

                                    if (ads1115_encode_config(&in, &raw) !=
                                            ADS1115_OK ||
                                        ads1115_decode_config(raw, &out) !=
                                            ADS1115_OK) {
                                        mismatches++;
                                        continue;
                                    }
                                    if (out.channel != in.channel ||
                                        out.pga != in.pga ||
                                        out.mode != in.mode ||
                                        out.rate != in.rate ||
                                        out.comp_mode != in.comp_mode ||
                                        out.comp_pol != in.comp_pol ||
                                        out.comp_lat != in.comp_lat ||
                                        out.comp_que != in.comp_que) {
                                        mismatches++;
                                    }
                                    checked++;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK_EQ(mismatches, 0);
    CHECK_EQ_U(checked, 12288u);
}

static void test_conversion_data_format(void)
{
    /* SBAS444E Table 7-3, "Input Signal Versus Ideal Output Code":
     *   >= +FS(2^15-1)/2^15  -> 7FFFh
     *   +FS/2^15             -> 0001h
     *   0                    -> 0000h
     *   -FS/2^15             -> FFFFh
     *   <= -FS               -> 8000h
     * Two's complement, section 7.5.4. */
    int16_t code = 0;

    CHECK_STATUS(ads1115_decode_conversion(0x7FFFu, &code), ADS1115_OK);
    CHECK_EQ(code, 32767);
    CHECK_STATUS(ads1115_decode_conversion(0x0001u, &code), ADS1115_OK);
    CHECK_EQ(code, 1);
    CHECK_STATUS(ads1115_decode_conversion(0x0000u, &code), ADS1115_OK);
    CHECK_EQ(code, 0);
    CHECK_STATUS(ads1115_decode_conversion(0xFFFFu, &code), ADS1115_OK);
    CHECK_EQ(code, -1);
    CHECK_STATUS(ads1115_decode_conversion(0x8000u, &code), ADS1115_OK);
    CHECK_EQ(code, -32768);

    /* Just either side of the sign boundary. */
    CHECK_STATUS(ads1115_decode_conversion(0x8001u, &code), ADS1115_OK);
    CHECK_EQ(code, -32767);
    CHECK_STATUS(ads1115_decode_conversion(0x7FFEu, &code), ADS1115_OK);
    CHECK_EQ(code, 32766);

    /* Byte-order discriminators: a swapped-byte defect turns each of these
     * into the other.  moduleate.md section 6 requires the bench to catch a
     * deliberate swapped-result-bytes regression. */
    CHECK_STATUS(ads1115_decode_conversion(0x0100u, &code), ADS1115_OK);
    CHECK_EQ(code, 256);
    CHECK_STATUS(ads1115_decode_conversion(0x0001u, &code), ADS1115_OK);
    CHECK_EQ(code, 1);
    CHECK_STATUS(ads1115_decode_conversion(0x1234u, &code), ADS1115_OK);
    CHECK_EQ(code, 4660); /* a swap would give 0x3412 = 13330 */
    CHECK_STATUS(ads1115_decode_conversion(0x3412u, &code), ADS1115_OK);
    CHECK_EQ(code, 13330);

    /* Single-ended measurements normally occupy 0000h..7FFFh, but the
     * section 7.5.4 note records that device offset can still produce
     * negative codes near 0 V.  Such a reading is valid data, not an error. */
    CHECK_STATUS(ads1115_decode_conversion(0xFFFEu, &code), ADS1115_OK);
    CHECK_EQ(code, -2);
}

static void test_lsb_and_voltage(void)
{
    /* FSR / 2^15 from Table 8-3, in picovolts. */
    static const int32_t expected[6] = {187500000, 125000000, 62500000,
                                        31250000,  15625000,  7812500};
    int i;
    int64_t pv = 0;

    for (i = 0; i < 6; i++) {
        int32_t lsb = 0;
        CHECK_STATUS(ads1115_lsb_picovolts((ads1115_pga_t)i, &lsb), ADS1115_OK);
        CHECK_EQ(lsb, expected[i]);
    }

    /* Positive full scale at +-4.096 V: 32767 * 125000 nV = 4.095875 V. */
    CHECK_STATUS(ads1115_code_to_picovolts(ADS1115_PGA_4_096V, 32767, &pv),
                 ADS1115_OK);
    CHECK_EQ(pv, 4095875000000LL);
    /* Negative full scale: -32768 * 125 uV = exactly -4.096 V. */
    CHECK_STATUS(ads1115_code_to_picovolts(ADS1115_PGA_4_096V, -32768, &pv),
                 ADS1115_OK);
    CHECK_EQ(pv, -4096000000000LL);
    CHECK_STATUS(ads1115_code_to_picovolts(ADS1115_PGA_4_096V, 0, &pv),
                 ADS1115_OK);
    CHECK_EQ(pv, 0);
    /* Smallest step at the smallest range is 7.8125 uV, the reason this API
     * is in picovolts rather than nanovolts. */
    CHECK_STATUS(ads1115_code_to_picovolts(ADS1115_PGA_0_256V, 1, &pv),
                 ADS1115_OK);
    CHECK_EQ(pv, 7812500LL);

    /* A ladder tap near 0.66 V at +-4.096 V would read about
     * 0.66 / 125e-6 = 5280 codes.  Checking the arithmetic only; the actual
     * tap voltage is an unmeasured hardware quantity (Q07). */
    CHECK_STATUS(ads1115_code_to_picovolts(ADS1115_PGA_4_096V, 5280, &pv),
                 ADS1115_OK);
    CHECK_EQ(pv, 660000000000LL);
}

static void test_conversion_deadline(void)
{
    /* Project formula, moduleate.md section 4 / K6: 2 / rate + 10 ms, with
     * the division rounded up so the deadline is never short.
     *   8 SPS : ceil(2000000/8)   = 250000 -> 260000 us
     *  16 SPS : ceil(2000000/16)  = 125000 -> 135000 us
     *  32 SPS : ceil(2000000/32)  =  62500 ->  72500 us
     *  64 SPS : ceil(2000000/64)  =  31250 ->  41250 us
     * 128 SPS : ceil(2000000/128) =  15625 ->  25625 us
     * 250 SPS : ceil(2000000/250) =   8000 ->  18000 us
     * 475 SPS : ceil(2000000/475) =   4211 ->  14211 us  (4210.526...)
     * 860 SPS : ceil(2000000/860) =   2326 ->  12326 us  (2325.581...) */
    static const uint32_t expected[8] = {260000u, 135000u, 72500u, 41250u,
                                         25625u,  18000u,  14211u, 12326u};
    int i;

    for (i = 0; i < 8; i++) {
        uint32_t deadline = 0u;
        CHECK_STATUS(ads1115_conversion_deadline_us((ads1115_rate_t)i,
                                                    &deadline),
                     ADS1115_OK);
        CHECK_EQ_U(deadline, expected[i]);
        /* Every project deadline must be requestable through the API. */
        CHECK(deadline <= ADS1115_MAX_TIMEOUT_US);
    }

    /* SBAS444E section 5.5 specifies data rate variation of -10% to +10% at
     * all data rates.  A conversion can therefore take up to 1/(0.9*rate).
     * The deadline must exceed that worst case at every rate. */
    for (i = 0; i < 8; i++) {
        uint32_t deadline = 0u;
        uint16_t sps = 0u;
        uint64_t worst_us;
        CHECK_STATUS(ads1115_conversion_deadline_us((ads1115_rate_t)i,
                                                    &deadline),
                     ADS1115_OK);
        CHECK_STATUS(ads1115_rate_sps((ads1115_rate_t)i, &sps), ADS1115_OK);
        /* 1 / (0.9 * sps) seconds, in microseconds, rounded up. */
        worst_us = (10000000ULL + (uint64_t)sps * 9ULL - 1ULL) /
                   ((uint64_t)sps * 9ULL);
        CHECK((uint64_t)deadline > worst_us);
    }
}

static void test_profile_gate(void)
{
    ads1115_config_t cfg = bench_config(ADS1115_CH_AIN0);

    /* The frozen profile of moduleate.md section 3 is +-4.096 V. */
    CHECK_STATUS(ads1115_project_gain_check(&cfg), ADS1115_OK);

    /* Other gains are outside the project's chosen gain policy.
     * No gain or profile has been physically qualified by this test. */
    cfg.pga = ADS1115_PGA_2_048V;
    CHECK_STATUS(ads1115_project_gain_check(&cfg), ADS1115_ERR_UNSUPPORTED);
    cfg.pga = ADS1115_PGA_6_144V;
    CHECK_STATUS(ads1115_project_gain_check(&cfg), ADS1115_ERR_UNSUPPORTED);

    /* Gain-only policy deliberately does not restrict mode/rate.
     * A separate application profile validator must enforce those fields. */
    cfg.pga = ADS1115_PGA_4_096V;
    cfg.rate = ADS1115_DR_860SPS;
    cfg.mode = ADS1115_MODE_CONTINUOUS;
    CHECK_STATUS(ads1115_project_gain_check(&cfg), ADS1115_OK);
    cfg.rate = ADS1115_DR_8SPS;
    CHECK_STATUS(ads1115_project_gain_check(&cfg), ADS1115_OK);
}

void register_encoding_tests(void)
{
    test_register("encoding/reset_value_reconstruction",
                  test_reset_value_reconstruction);
    test_register("encoding/channel_field", test_channel_field);
    test_register("encoding/pga_field", test_pga_field);
    test_register("encoding/data_rate_field", test_data_rate_field);
    test_register("encoding/mode_and_comparator_fields",
                  test_mode_and_comparator_fields);
    test_register("encoding/decode_config", test_decode_config);
    test_register("encoding/encode_decode_round_trip",
                  test_encode_decode_round_trip);
    test_register("encoding/conversion_data_format",
                  test_conversion_data_format);
    test_register("encoding/lsb_and_voltage", test_lsb_and_voltage);
    test_register("encoding/conversion_deadline", test_conversion_deadline);
    test_register("encoding/profile_gate", test_profile_gate);
}
