// Awa-TTS Ultra-Tiny Cross-Platform Native Acoustic TTS Engine (Zero-STL C++20, ~50 KB!)
// Supports:
//   - Direct Hiragana / Katakana input (with optional ', /, _, punctuation) -> 24 kHz WAV
//   - Automatic 2-engine chaining with separate Kanji G2P engine (--g2p <g2p_bin> <g2p_model|cf|win|ext:...>)
//   - Both K2FN (Silky Final 16-phase: S1/S2/S3) and K2V2 (M1/M2/M3) <= 2 KB binaries!
// Build (macOS): clang++ -std=c++20 -Oz -fno-exceptions -fno-rtti -nostdlib++ -Wl,-dead_strip -Wl,-S awa_tts.cpp -o awa-tts && strip -x awa-tts
// Build (Linux): clang++ -std=c++20 -Oz -fno-exceptions -fno-rtti -Wl,--gc-sections -s awa_tts.cpp -o awa-tts -lm
// Build (Win)  : clang++ -std=c++20 -Oz -fno-exceptions -fno-rtti -s awa_tts.cpp -o awa-tts.exe
#ifdef AWA_WASM
#include "awa_wasm_shim.h"
#else
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#define AWA_POPEN _popen
#define AWA_PCLOSE _pclose
#else
#define AWA_POPEN popen
#define AWA_PCLOSE pclose
#endif
#endif

static constexpr int VOCAB = 56;
static constexpr int N_BASE = 36;
static constexpr int N_ART = 24;
static constexpr int N_PROS = 16;
static constexpr int QMAX = 15;
static constexpr int N_SYM = 31;
static constexpr int CDF_TOT = 16384;
static constexpr float LOG_STEP_B = 0.038f;
static constexpr int SR = 24000;
static constexpr int HOP = 256;
static constexpr int N_FFT_H = 512;
static constexpr int N_BINS_H = 257;
static constexpr int N_FFT_N = 256;
static constexpr int N_BINS_N = 129;
static constexpr double PI = 3.14159265358979323846;

// Minimal growable pod array (zero libc++ / std::vector overhead!)
template <typename T>
struct Vec {
    T* d = nullptr;
    int n = 0, cap = 0;
    ~Vec() { std::free(d); }
    void reserve(int c) {
        if (c > cap) {
            int nc = cap ? cap * 2 : 64;
            while (nc < c) nc *= 2;
            d = (T*)std::realloc(d, (size_t)nc * sizeof(T));
            cap = nc;
        }
    }
    void resize(int m) { reserve(m); if (m > n) std::memset((void*)(d + n), 0, (size_t)(m - n) * sizeof(T)); n = m; }
    void push(T v) { if (n == cap) reserve(n + 1); d[n++] = v; }
    T& operator[](int i) { return d[i]; }
    const T& operator[](int i) const { return d[i]; }
};

// ---------------- IEEE 754 float16 -> float32 ----------------
static float f16_to_f32(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31;
    uint32_t e = (h >> 10) & 31;
    uint32_t m = h & 1023;
    uint32_t out;
    if (e == 0) {
        if (m == 0) out = s;
        else {
            e = 1;
            while ((m & 1024) == 0) { m <<= 1; e--; }
            m &= 1023;
            out = s | ((e + 112) << 23) | (m << 13);
        }
    } else if (e == 31) {
        out = s | 0x7f800000u | (m << 13);
    } else {
        out = s | ((e + 112) << 23) | (m << 13);
    }
    float f;
    std::memcpy(&f, &out, 4);
    return f;
}

static uint16_t rd_u16(const uint8_t* b, int& at) {
    uint16_t v = (uint16_t)b[at] | ((uint16_t)b[at + 1] << 8);
    at += 2;
    return v;
}

static void unpack_i8(const uint8_t* b, int& at, float* out, int cnt) {
    float sc = f16_to_f32(rd_u16(b, at));
    for (int i = 0; i < cnt; i++) out[i] = (float)(int8_t)b[at + i] * sc;
    at += cnt;
}

// ---------------- Exact 30-Line Arithmetic / Range Decoder ----------------
static void build_cdf(uint8_t p0_b, uint8_t beta_b, int64_t cdf[N_SYM + 1]) {
    double p0 = 0.05 + (p0_b / 255.0) * 0.90;
    double beta = 0.15 + (beta_b / 255.0) * 2.50;
    double w[N_SYM], wsum = 0.0;
    for (int i = 0; i < N_SYM; i++) {
        int k = i - QMAX;
        w[i] = (k == 0) ? 0.0 : std::exp(-beta * std::abs(k));
        wsum += w[i];
    }
    int64_t counts[N_SYM], csum = 0;
    for (int i = 0; i < N_SYM; i++) {
        double p = (i == QMAX) ? p0 : (1.0 - p0) * (w[i] / wsum);
        int64_t c = (int64_t)std::llround(p * (CDF_TOT - N_SYM));
        if (c < 1) c = 1;
        counts[i] = c;
        csum += c;
    }
    counts[QMAX] += CDF_TOT - csum;
    if (counts[QMAX] < 1) {
        int best = 0;
        csum = 0;
        for (int i = 0; i < N_SYM; i++) {
            if (counts[i] < 1) counts[i] = 1;
            csum += counts[i];
            if (counts[i] > counts[best]) best = i;
        }
        counts[best] += CDF_TOT - csum;
    }
    cdf[0] = 0;
    for (int i = 0; i < N_SYM; i++) cdf[i + 1] = cdf[i] + counts[i];
}

static void range_decode(const uint8_t* buf, int blen, int n_syms, const int64_t cdf[N_SYM + 1], int16_t* out) {
    constexpr int64_t TOP = 1LL << 30, HALF = 1LL << 29, QTR = 1LL << 28;
    int bi = 0, nb = blen * 8;
    auto next_bit = [&]() -> int64_t {
        if (bi < nb) {
            int bit = (buf[bi >> 3] >> (7 - (bi & 7))) & 1;
            bi++;
            return bit;
        }
        return 0;
    };
    int64_t val = 0;
    for (int i = 0; i < 30; i++) val = (val << 1) | next_bit();
    int64_t lo = 0, hi = TOP - 1;
    for (int i = 0; i < n_syms; i++) {
        int64_t rng = hi - lo + 1;
        int64_t scaled = ((val - lo + 1) * CDF_TOT - 1) / rng;
        int l = 0, r = N_SYM - 1;
        while (l < r) {
            int mid = (l + r + 1) >> 1;
            if (cdf[mid] <= scaled) l = mid; else r = mid - 1;
        }
        out[i] = (int16_t)(l - QMAX);
        hi = lo + (rng * cdf[l + 1]) / CDF_TOT - 1;
        lo = lo + (rng * cdf[l]) / CDF_TOT;
        for (;;) {
            if (hi < HALF) {
            } else if (lo >= HALF) {
                val -= HALF; lo -= HALF; hi -= HALF;
            } else if (lo >= QTR && hi < 3 * QTR) {
                val -= QTR; lo -= QTR; hi -= QTR;
            } else break;
            lo <<= 1;
            hi = (hi << 1) | 1;
            val = (val << 1) | next_bit();
        }
    }
}

// ---------------- Layout ja-l1-1 Phoneme Tables & Japanese Hiragana/Katakana Frontend ----------------
// 0:<pad> 1:<bos> 2:<eos> 3:<sp> 4:<unk> 5:_ 6:? 7:!
// 8..12: a i u e o | 13..17: A I U E O
// 18..36: k g s z t d n h b p m y r w f j v N cl
// 37..55: sh ch ts ky gy hy by py my ny ry fy ty dy kw gw
static const char* const SYMS[VOCAB] = {
    "<pad>","<bos>","<eos>","<sp>","<unk>","_","?","!",
    "a","i","u","e","o","A","I","U","E","O",
    "k","g","s","z","t","d","n","h","b","p","m","y","r","w","f","j","v","N","cl",
    "sh","ch","ts","ky","gy","hy","by","py","my","ny","ry","fy","ty","dy","kw","gw"
};
enum {
    ID_PAD=0, ID_BOS=1, ID_EOS=2, ID_SP=3, ID_UNK=4, ID_PAU=5, ID_Q=6, ID_EX=7,
    ID_A=8, ID_I=9, ID_U=10, ID_E=11, ID_O=12,
    ID_UA=13, ID_UI=14, ID_UU=15, ID_UE=16, ID_UO=17,
    ID_K=18, ID_G=19, ID_S=20, ID_Z=21, ID_T=22, ID_D=23, ID_N0=24, ID_H=25, ID_B=26, ID_P=27,
    ID_M=28, ID_Y=29, ID_R=30, ID_W=31, ID_F=32, ID_J=33, ID_V=34, ID_N=35, ID_CL=36,
    ID_SH=37, ID_CH=38, ID_TS=39, ID_KY=40, ID_GY=41, ID_HY=42, ID_BY=43, ID_PY=44,
    ID_MY=45, ID_NY=46, ID_RY=47, ID_FY=48, ID_TY=49, ID_DY=50, ID_KW=51, ID_GW=52
};

static bool is_vowel_id(int id) { return id >= ID_A && id <= ID_O; }
static bool is_vless_v(int id) { return id >= ID_UA && id <= ID_UO; }
static bool is_break_id(int id) { return id == ID_BOS || id == ID_EOS || id == ID_SP || id == ID_PAU || id == ID_Q || id == ID_EX; }
static bool is_major_break(int id) { return id == ID_PAU || id == ID_EOS || id == ID_Q || id == ID_EX; }
static bool is_voiceless_c(int id) {
    return id==ID_K||id==ID_S||id==ID_T||id==ID_H||id==ID_P||id==ID_F||
           id==ID_SH||id==ID_CH||id==ID_TS||id==ID_KY||id==ID_HY||id==ID_PY||id==ID_FY||id==ID_TY||id==ID_KW;
}
static bool is_fric(int id) { return id==ID_S||id==ID_SH||id==ID_H||id==ID_F||id==ID_HY||id==ID_FY; }
static bool is_mora_end(int id) { return (id >= ID_A && id <= ID_UO) || id == ID_N || id == ID_CL; }
static bool is_aspirated_fric(int id) {
    return is_vless_v(id) || id==ID_S||id==ID_SH||id==ID_H||id==ID_F||id==ID_CH||id==ID_TS||
           id==ID_T||id==ID_K||id==ID_P||id==ID_HY||id==ID_KY||id==ID_PY||id==ID_TY;
}

// Decode UTF-8 -> Unicode codepoints
static void utf8_to_cp(const char* s, Vec<uint32_t>& out) {
    const uint8_t* p = (const uint8_t*)s;
    while (*p) {
        uint32_t c = *p;
        if (c < 0x80) { out.push(c); p++; }
        else if ((c & 0xE0) == 0xC0 && p[1]) { out.push(((c & 0x1F) << 6) | (p[1] & 0x3F)); p += 2; }
        else if ((c & 0xF0) == 0xE0 && p[1] && p[2]) { out.push(((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F)); p += 3; }
        else if ((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { out.push(((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F)); p += 4; }
        else p++;
    }
}

static bool has_kanji_or_alnum(const char* s) {
    Vec<uint32_t> cps;
    utf8_to_cp(s, cps);
    for (int i = 0; i < cps.n; i++) {
        uint32_t c = cps[i];
        if ((c >= 0x4E00 && c <= 0x9FFF) || c == 0x3005 || (c >= '0' && c <= '9') ||
            (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xFF10 && c <= 0xFF5A))
            return true;
    }
    return false;
}

// Katakana U+30A1..U+30FA -> 1 or 2 phoneme IDs (matches frontend.py ONE exactly!)
struct Mora { int p[2]; int n; };

static bool kana_one(uint32_t c, Mora& m) {
    // Table for U+30A1 (ァ) .. U+30FA (ヺ): 90 entries
    static const int8_t C1[90] = {
        ID_A,ID_A,ID_I,ID_I,ID_U,ID_U,ID_E,ID_E,ID_O,ID_O, // ァアィイゥウェエォオ
        ID_K,ID_G,ID_K,ID_G,ID_K,ID_G,ID_K,ID_G,ID_K,ID_G, // カガキギクグケゲコゴ
        ID_S,ID_Z,ID_SH,ID_J,ID_S,ID_Z,ID_S,ID_Z,ID_S,ID_Z,// サザシジスズセゼソゾ
        ID_T,ID_D,ID_CH,ID_J,ID_CL,ID_TS,ID_Z,ID_T,ID_D,ID_T,ID_D, // タダチヂッツヅテデトド
        ID_N0,ID_N0,ID_N0,ID_N0,ID_N0,                     // ナニヌネノ
        ID_H,ID_B,ID_P,ID_H,ID_B,ID_P,ID_F,ID_B,ID_P,ID_H,ID_B,ID_P,ID_H,ID_B,ID_P, // ハバパ..ホボポ
        ID_M,ID_M,ID_M,ID_M,ID_M,                          // マミムメモ
        ID_Y,ID_Y,ID_Y,ID_Y,ID_Y,ID_Y,                     // ャヤュユョヨ
        ID_R,ID_R,ID_R,ID_R,ID_R,                          // ラリルレロ
        ID_W,ID_W,ID_I,ID_E,ID_O,ID_N,ID_V,                // ヮワヰヱヲンヴ
        ID_K,ID_K,ID_V,ID_V,ID_V,ID_V                      // ヵヶヷヸヹヺ
    };
    static const int8_t C2[90] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        ID_A,ID_A,ID_I,ID_I,ID_U,ID_U,ID_E,ID_E,ID_O,ID_O,
        ID_A,ID_A,ID_I,ID_I,ID_U,ID_U,ID_E,ID_E,ID_O,ID_O,
        ID_A,ID_A,ID_I,ID_I,-1,ID_U,ID_U,ID_E,ID_E,ID_O,ID_O,
        ID_A,ID_I,ID_U,ID_E,ID_O,
        ID_A,ID_A,ID_A,ID_I,ID_I,ID_I,ID_U,ID_U,ID_U,ID_E,ID_E,ID_E,ID_O,ID_O,ID_O,
        ID_A,ID_I,ID_U,ID_E,ID_O,
        ID_A,ID_A,ID_U,ID_U,ID_O,ID_O,
        ID_A,ID_I,ID_U,ID_E,ID_O,
        ID_A,ID_A,-1,-1,-1,-1,ID_U,
        ID_A,ID_E,ID_A,ID_I,ID_E,ID_O
    };
    if (c < 0x30A1 || c > 0x30FA) return false;
    int idx = (int)(c - 0x30A1);
    m.p[0] = C1[idx];
    if (C2[idx] >= 0) { m.p[1] = C2[idx]; m.n = 2; } else { m.n = 1; }
    return true;
}

static bool kana_two(uint32_t h, uint32_t s, Mora& m) {
    // Small kana: ァ(A1) ィ(A3) ゥ(A5) ェ(A7) ォ(A9) ャ(E3) ュ(E5) ョ(E7) ヮ(EE)
    int sv = -1;
    if (s == 0x30E3) sv = ID_A; else if (s == 0x30E5) sv = ID_U;
    else if (s == 0x30E7) sv = ID_O; else if (s == 0x30A7) sv = ID_E;
    if (sv >= 0) {
        int th = -1;
        switch (h) {
            case 0x30AD: th = ID_KY; break; // キ
            case 0x30AE: th = ID_GY; break; // ギ
            case 0x30B7: th = ID_SH; break; // シ
            case 0x30B8: th = ID_J;  break; // ジ
            case 0x30C1: th = ID_CH; break; // チ
            case 0x30C2: th = ID_J;  break; // ヂ
            case 0x30CB: th = ID_NY; break; // ニ
            case 0x30D2: th = ID_HY; break; // ヒ
            case 0x30D3: th = ID_BY; break; // ビ
            case 0x30D4: th = ID_PY; break; // ピ
            case 0x30DF: th = ID_MY; break; // ミ
            case 0x30EA: th = ID_RY; break; // リ
        }
        if (th >= 0) { m.p[0] = th; m.p[1] = sv; m.n = 2; return true; }
    }
    int v5 = -1;
    if (s == 0x30A1) v5 = ID_A; else if (s == 0x30A3) v5 = ID_I; else if (s == 0x30A5) v5 = ID_U;
    else if (s == 0x30A7) v5 = ID_E; else if (s == 0x30A9) v5 = ID_O;
    if (h == 0x30D5) { // フ
        if (v5 >= 0 && v5 != ID_U) { m.p[0] = ID_F; m.p[1] = v5; m.n = 2; return true; }
        if (s == 0x30E3 || s == 0x30E5 || s == 0x30E7) { m.p[0] = ID_FY; m.p[1] = (s==0x30E3?ID_A:(s==0x30E5?ID_U:ID_O)); m.n = 2; return true; }
    } else if (h == 0x30C6 || h == 0x30C7) { // テ デ
        int c0 = (h == 0x30C6) ? ID_T : ID_D, cy = (h == 0x30C6) ? ID_TY : ID_DY;
        if (s == 0x30A3) { m.p[0] = c0; m.p[1] = ID_I; m.n = 2; return true; }
        if (s == 0x30E3 || s == 0x30E5 || s == 0x30E7) { m.p[0] = cy; m.p[1] = (s==0x30E3?ID_A:(s==0x30E5?ID_U:ID_O)); m.n = 2; return true; }
    } else if (h == 0x30C8 && s == 0x30A5) { m.p[0] = ID_T; m.p[1] = ID_U; m.n = 2; return true; }
    else if (h == 0x30C9 && s == 0x30A5) { m.p[0] = ID_D; m.p[1] = ID_U; m.n = 2; return true; }
    else if (h == 0x30A6 && (s == 0x30A3 || s == 0x30A7 || s == 0x30A9)) { m.p[0] = ID_W; m.p[1] = v5; m.n = 2; return true; }
    else if (h == 0x30F4 && v5 >= 0 && v5 != ID_U) { m.p[0] = ID_V; m.p[1] = v5; m.n = 2; return true; }
    else if (h == 0x30C4 && v5 >= 0 && v5 != ID_U) { m.p[0] = ID_TS; m.p[1] = v5; m.n = 2; return true; }
    else if (h == 0x30B9 && s == 0x30A3) { m.p[0] = ID_S; m.p[1] = ID_I; m.n = 2; return true; }
    else if (h == 0x30BA && s == 0x30A3) { m.p[0] = ID_Z; m.p[1] = ID_I; m.n = 2; return true; }
    else if (h == 0x30A4 && s == 0x30A7) { m.p[0] = ID_Y; m.p[1] = ID_E; m.n = 2; return true; }
    else if ((h == 0x30AF || h == 0x30B0) && (v5 >= 0 || s == 0x30EE)) {
        m.p[0] = (h == 0x30AF) ? ID_KW : ID_GW;
        m.p[1] = (s == 0x30EE) ? ID_A : v5;
        m.n = 2; return true;
    }
    return false;
}

static bool is_small_kana(uint32_t c) {
    return c==0x30A1||c==0x30A3||c==0x30A5||c==0x30A7||c==0x30A9||c==0x30E3||c==0x30E5||c==0x30E7||c==0x30EE;
}

static void moras_of(const uint32_t* s, int len, Vec<Mora>& out) {
    int i = 0;
    while (i < len) {
        Mora m;
        if (i + 1 < len && is_small_kana(s[i + 1]) && kana_two(s[i], s[i + 1], m)) {
            out.push(m); i += 2; continue;
        }
        if (s[i] == 0x30FC) { // ー
            if (out.n > 0 && out[out.n - 1].n == 1 && out[out.n - 1].p[0] == ID_N) {
                m.p[0] = ID_N; m.n = 1; out.push(m);
            } else {
                int last_v = -1;
                for (int k = out.n - 1; k >= 0 && last_v < 0; k--)
                    for (int j = out[k].n - 1; j >= 0; j--)
                        if (is_vowel_id(out[k].p[j])) { last_v = out[k].p[j]; break; }
                if (last_v >= 0) { m.p[0] = last_v; m.n = 1; out.push(m); }
            }
        } else if (kana_one(s[i], m)) {
            out.push(m);
        }
        i++;
    }
}

// Convert Hiragana/Katakana + optional accent (', /, _) & punctuation -> exact (ids, pit) with Japanese devoicing!
static bool text_to_ids_pit(const char* input, Vec<int>& ids, Vec<int>& pit) {
    Vec<uint32_t> raw;
    utf8_to_cp(input, raw);

    // Detect trailing punctuation (?, !, 。)
    int fin = 0;
    for (int i = raw.n - 1; i >= 0; i--) {
        uint32_t c = raw[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x3000) continue;
        if (c == '?' || c == 0xFF1F) { fin = ID_Q; break; }
        if (c == '!' || c == 0xFF01) { fin = ID_EX; break; }
        if (c == 0x3002 || c == '.') { fin = ID_PAU; break; }
        break;
    }

    // Normalize Hiragana -> Katakana and punctuation -> separators ('_' for 、。！？, '/' for / or space)
    struct Phrase { Vec<uint32_t> s; int sep; }; // sep: 0=none, 1='/', 2='_'
    Vec<Phrase> phrases;
    auto push_phrase = [&](Vec<uint32_t>& cur, int sep) {
        if (cur.n == 0) {
            if (phrases.n > 0 && sep == 2) phrases[phrases.n - 1].sep = 2;
            return;
        }
        phrases.resize(phrases.n + 1);
        Phrase& p = phrases[phrases.n - 1];
        p.s.d = cur.d; p.s.n = cur.n; p.s.cap = cur.cap;
        cur.d = nullptr; cur.n = cur.cap = 0;
        p.sep = sep;
    };
    Vec<uint32_t> cur;
    for (int i = 0; i < raw.n; i++) {
        uint32_t c = raw[i];
        if (c >= 0x3041 && c <= 0x3096) c += 0x60; // Hiragana -> Katakana!
        if (c == '/' || c == ' ' || c == 0x3000) { push_phrase(cur, 1); }
        else if (c == '_' || c == 0x3001 || c == ',' || c == 0x3002 || c == '.' || c == '?' || c == 0xFF1F || c == '!' || c == 0xFF01) {
            push_phrase(cur, 2);
        } else if (c == '\'' || (c >= 0x30A1 && c <= 0x30FA) || c == 0x30FC) {
            cur.push(c);
        }
    }
    push_phrase(cur, 0);

    Vec<Mora> moras;
    Vec<int> high, brk, falls_end;
    for (int pi = 0; pi < phrases.n; pi++) {
        const Phrase& ph = phrases[pi];
        Vec<uint32_t> plain, pre;
        int at = -1;
        for (int i = 0; i < ph.s.n; i++) {
            if (ph.s[i] == '\'') { if (at < 0) at = i; }
            else { plain.push(ph.s[i]); if (at < 0) pre.push(ph.s[i]); }
        }
        if (plain.n == 0) continue;
        Vec<Mora> pm;
        moras_of(plain.d, plain.n, pm);
        if (pm.n == 0) continue;
        int n = pm.n, nucleus = n;
        if (at > 0) {
            Vec<Mora> pre_m;
            moras_of(pre.d, pre.n, pre_m);
            nucleus = pre_m.n;
        }
        if (nucleus >= n) nucleus = 0;
        for (int j = 0; j < n; j++) {
            int h = (nucleus == 1) ? (j == 0 ? 1 : 0) : ((j > 0 && (nucleus == 0 || j < nucleus)) ? 1 : 0);
            high.push(h); brk.push(0); falls_end.push(0); moras.push(pm[j]);
        }
        if (ph.s.n > 0 && ph.s[ph.s.n - 1] == '\'') falls_end[falls_end.n - 1] = 1;
        if (ph.sep != 0) brk[brk.n - 1] = ph.sep;
    }
    for (int pi = 0; pi < phrases.n; pi++) std::free(phrases[pi].s.d);
    if (moras.n == 0) return false;
    brk[brk.n - 1] = 0;

    ids.push(ID_BOS); pit.push(0);
    for (int j = 0; j < moras.n; j++) {
        bool last_of_phrase = (brk[j] != 0) || (j + 1 == moras.n);
        int val = !high[j] ? 1 : ((!last_of_phrase && !high[j + 1]) ? 3 : 2);
        if (falls_end[j]) val = 3;
        for (int k = 0; k < moras[j].n; k++) { ids.push(moras[j].p[k]); pit.push(val); }
        if (brk[j] == 1) { ids.push(ID_SP); pit.push(0); }
        else if (brk[j] == 2) { ids.push(ID_PAU); pit.push(0); }
    }
    if (fin) { ids.push(fin); pit.push(0); }
    ids.push(ID_EOS); pit.push(0);

    // Exact Japanese vowel devoicing (frontend.py::devoice)
    struct DMora { int onset0, onset_last, end_idx, p, after; };
    Vec<DMora> dm;
    int o0 = -1, ol = -1;
    for (int i = 0; i < ids.n; i++) {
        int s = ids[i];
        if (s == ID_SP || s == ID_PAU || s == ID_Q || s == ID_EX || s == ID_EOS) {
            if (dm.n > 0 && (dm[dm.n - 1].after == 0 || dm[dm.n - 1].after == ID_SP)) dm[dm.n - 1].after = s;
        } else if (is_mora_end(s)) {
            dm.push({o0, ol, i, pit[i], 0});
            o0 = ol = -1;
        } else if (!is_break_id(s) && s != ID_PAD && s != ID_UNK) {
            if (o0 < 0) o0 = s;
            ol = s;
        }
    }
    auto is_last = [](int a) { return a == ID_PAU || a == ID_Q || a == ID_EX || a == ID_EOS; };
    auto cand = [&](const DMora& m) {
        int v = ids[m.end_idx];
        return (v == ID_I || v == ID_U) && m.onset_last >= 0 && is_voiceless_c(m.onset_last);
    };
    auto can_dv = [&](int k) {
        const DMora& m = dm[k];
        if (k + 1 < dm.n && !is_last(m.after)) {
            const DMora& nxt = dm[k + 1];
            return m.p != 3 && ids[nxt.end_idx] != ID_CL && nxt.onset0 >= 0 && is_voiceless_c(nxt.onset0);
        }
        return m.onset_last == ID_S && ids[m.end_idx] == ID_U;
    };
    Vec<int> done; done.resize(dm.n);
    for (int k = 0; k < dm.n; ) {
        if (!cand(dm[k]) || (k > 0 && done[k - 1]) || !can_dv(k)) { k++; continue; }
        if (k + 1 < dm.n && !is_last(dm[k].after) && dm[k + 1].onset0 >= 0 && is_fric(dm[k + 1].onset0) && cand(dm[k + 1]) && can_dv(k + 1)) {
            done[k + 1] = 1; k += 2; continue;
        }
        done[k] = 1; k++;
    }
    for (int k = 0; k < dm.n; k++) {
        if (done[k]) {
            int& v = ids[dm[k].end_idx];
            if (v == ID_I) v = ID_UI;
            else if (v == ID_U) v = ID_UU;
        }
    }
    return true;
}

// ---------------- Zero-Byte Articulatory (56x24), M_phon (56x36) & Prosody_v2 (Lx16) ----------------
static void build_articulatory(float art[VOCAB][N_ART]) {
    std::memset(art, 0, sizeof(float) * VOCAB * N_ART);
    static const float VP[5][5] = {
        {0.0f,1.0f,0.0f,0.0f,0.0f}, {1.0f,0.0f,1.0f,0.0f,0.0f}, {1.0f,0.0f,0.0f,1.0f,0.7f},
        {0.0f,0.3f,1.0f,0.0f,0.0f}, {0.0f,0.3f,0.0f,1.0f,1.0f}
    };
    struct CP { int8_t id, v, man, pl; float pal; };
    static const CP CPROPS[] = {
        {ID_K,0,15,22,0},{ID_G,1,15,22,0},{ID_S,0,16,21,0},{ID_Z,1,16,21,0},{ID_T,0,15,21,0},{ID_D,1,15,21,0},
        {ID_N0,1,18,21,0},{ID_H,0,16,0,0},{ID_B,1,15,20,0},{ID_P,0,15,20,0},{ID_M,1,18,20,0},{ID_Y,1,19,22,1},
        {ID_R,1,19,21,0},{ID_W,1,19,20,0.5f},{ID_F,0,16,20,0},{ID_J,1,17,22,1},{ID_V,1,16,20,0},
        {ID_SH,0,16,22,1},{ID_CH,0,17,22,1},{ID_TS,0,17,21,0},{ID_KY,0,15,22,1},{ID_GY,1,15,22,1},
        {ID_HY,0,16,22,1},{ID_BY,1,15,20,1},{ID_PY,0,15,20,1},{ID_MY,1,18,20,1},{ID_NY,1,18,21,1},
        {ID_RY,1,19,21,1},{ID_FY,0,16,20,1},{ID_TY,0,15,21,1},{ID_DY,1,15,21,1},{ID_KW,0,15,22,0.5f},{ID_GW,1,15,22,0.5f}
    };
    for (int i = 0; i <= 4; i++) art[i][0] = 1.0f;
    art[ID_BOS][1] = 1.0f; art[ID_EOS][2] = 1.0f; art[ID_SP][3] = 1.0f;
    art[ID_PAU][3] = 1.0f; art[ID_Q][3] = 1.0f; art[ID_Q][4] = 1.0f; art[ID_EX][3] = 1.0f; art[ID_EX][5] = 1.0f;
    for (int v = 0; v < 5; v++) {
        art[ID_A + v][6] = 1.0f; art[ID_A + v][14] = 1.0f;
        art[ID_UA + v][6] = 1.0f; art[ID_UA + v][7] = 1.0f;
        for (int k = 0; k < 5; k++) { art[ID_A + v][8 + k] = VP[v][k]; art[ID_UA + v][8 + k] = VP[v][k]; }
    }
    art[ID_N][13] = 1.0f; art[ID_N][14] = 1.0f; art[ID_N][18] = 1.0f; art[ID_N][22] = 0.5f; art[ID_N][23] = -1.0f;
    art[ID_CL][13] = 1.0f; art[ID_CL][15] = 1.0f; art[ID_CL][23] = -0.5f;
    for (const auto& c : CPROPS) {
        art[c.id][13] = 1.0f; art[c.id][14] = (float)c.v; art[c.id][c.man] = 1.0f;
        if (c.pl > 0) art[c.id][c.pl] = 1.0f;
        art[c.id][23] = c.pal;
    }
    for (int i = 0; i < VOCAB; i++) {
        float s = 0; for (int j = 0; j < N_ART; j++) s += art[i][j] * art[i][j];
        float nm = std::sqrt(s);
        if (nm > 1e-6f) for (int j = 0; j < N_ART; j++) art[i][j] /= nm;
    }
}

static void expand_base_dur(const float base[N_BASE], float out[VOCAB]) {
    // CORE_SYMS order: <bos>(0) <eos>(1) <sp>(2) _(3) ?(4) !(5) a..o(6..10) k..cl(11..29) sh(30) ch(31) ts(32) | deltas: 33,34,35
    static const int8_t B0[VOCAB] = {
        2, 0, 1, 2, 2, 3, 4, 5,
        6, 7, 8, 9, 10,  6, 7, 8, 9, 10,
        11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,
        30,31,32, 11,12,18,19,20,21,17,23,25,15,16, 11,12
    };
    static const int8_t D1[VOCAB] = {
        -1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1, 33,33,33,33,33,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1, 34,34,34,34,34,34,34,34,34,34,34, 35,35
    };
    for (int i = 0; i < VOCAB; i++) out[i] = base[B0[i]] + (D1[i] >= 0 ? base[D1[i]] : 0.0f);
}

static void compute_prosody_v2(const int* ids, const int* pit, int L, float* feat) {
    std::memset(feat, 0, (size_t)L * N_PROS * sizeof(float));
    float is_q = 0.0f;
    for (int i = 0; i < L; i++) if (ids[i] == ID_Q) is_q = 1.0f;

    int cum_falls = 0, i = 0;
    while (i < L) {
        if (is_break_id(ids[i])) { i++; continue; }
        int ps = i;
        while (i < L && !is_break_id(ids[i])) i++;
        int pe = i, plen = pe - ps;
        bool seen_fall = false, had_fall = false;
        for (int idx = 0; idx < plen; idx++) {
            int k = ps + idx;
            feat[k * N_PROS + 6] = (plen > 1) ? (float)idx / (float)(plen - 1) : 0.0f;
            feat[k * N_PROS + 7] = std::exp(-(float)(pe - 1 - k) / 2.0f);
            float ds = (float)cum_falls / 4.0f;
            feat[k * N_PROS + 8] = ds > 1.0f ? 1.0f : ds;
            if (seen_fall && pit[k] == 1) feat[k * N_PROS + 9] = 1.0f;
            if (pit[k] == 3) { seen_fall = true; had_fall = true; }
        }
        if (had_fall) cum_falls++;
        if (pe < L && ids[pe] == ID_PAU) cum_falls = cum_falls > 2 ? cum_falls - 2 : 0;
    }
    float denom = (L > 1) ? (float)(L - 1) : 1.0f;
    for (int k = 0; k < L; k++) {
        float* f = feat + k * N_PROS;
        if (pit[k] >= 0 && pit[k] <= 3) f[pit[k]] = 1.0f;
        f[4] = (float)k / denom;
        f[5] = std::exp(-(float)(L - 1 - k) / 4.0f);
        f[10] = is_q * (0.2f + 0.8f * std::exp(-(float)(L - 1 - k) / 5.0f));
        int tok = ids[k], nxt = (k + 1 < L) ? ids[k + 1] : ID_EOS;
        if (is_vowel_id(tok)) f[11] = 1.0f;
        else if (tok == ID_N) f[11] = 0.5f;
        else if (is_vless_v(tok) || tok == ID_CL) f[11] = -0.5f;
        else if (is_break_id(tok)) f[11] = -1.0f;
        if ((is_vowel_id(tok) || tok == ID_N) && is_major_break(nxt)) f[12] = 1.0f;
        if (k >= L - 3 && !is_major_break(tok) && tok != ID_BOS) f[13] = 1.0f;
        if (is_major_break(tok) || tok == ID_BOS) f[14] = 1.0f;
        if (is_aspirated_fric(tok)) f[15] = 1.0f;
        else if (tok == ID_Z || tok == ID_J || tok == ID_V) f[15] = 0.5f;
    }
}

// ---------------- 0-Byte Analytic Japanese Physical Spectral Prior (for A5V2 <= 768 B models) ----------------
static void build_analytic_spectral_prior(int ch, int cn, Vec<float>& prior_h, Vec<float>& prior_n) {
    double mel_max = std::log1p(12000.0 / 700.0);
    auto hz_to_mn = [&](double hz) { return std::log1p(hz / 700.0) / mel_max; };
    auto bump = [&](double hz, double c_hz, double bw, double amp) {
        double d = (hz_to_mn(hz) - hz_to_mn(c_hz)) / bw;
        return amp * std::exp(-0.5 * d * d);
    };
    auto solve_pinv = [&](int K, int M, const double* B, double* Bpinv) {
        // B is K x M; Bpinv = (B @ B^T)^-1 @ B (K x M) via Gauss-Jordan (exact match to np.linalg.pinv(B.T))
        double A[32][64];
        for (int i = 0; i < K; i++) {
            for (int j = 0; j < K; j++) {
                double s = 0; for (int m = 0; m < M; m++) s += B[i * M + m] * B[j * M + m];
                A[i][j] = s;
                A[i][K + j] = (i == j) ? 1.0 : 0.0;
            }
        }
        for (int i = 0; i < K; i++) {
            double piv = A[i][i];
            for (int j = 0; j < 2 * K; j++) A[i][j] /= piv;
            for (int r = 0; r < K; r++) if (r != i) {
                double f = A[r][i];
                for (int j = 0; j < 2 * K; j++) A[r][j] -= f * A[i][j];
            }
        }
        for (int i = 0; i < K; i++)
            for (int m = 0; m < M; m++) {
                double s = 0; for (int j = 0; j < K; j++) s += A[i][K + j] * B[j * M + m];
                Bpinv[i * M + m] = s;
            }
    };

    double hz_h[64], mh_n[64], hz_n[32], mn_n[32];
    double Bh[32 * 64], Bh_pinv[32 * 64], Bn[16 * 32], Bn_pinv[16 * 32];
    for (int m = 0; m < 64; m++) {
        double mel = mel_max * m / 63.0;
        hz_h[m] = 700.0 * std::expm1(mel); mh_n[m] = (double)m / 63.0;
        double th = mh_n[m] * PI;
        for (int k = 0; k < ch; k++) Bh[k * 64 + m] = std::cos((double)k * th);
    }
    for (int m = 0; m < 32; m++) {
        double mel = mel_max * m / 31.0;
        hz_n[m] = 700.0 * std::expm1(mel); mn_n[m] = (double)m / 31.0;
        double th = mn_n[m] * PI;
        for (int k = 0; k < cn; k++) Bn[k * 32 + m] = std::cos((double)k * th);
    }
    solve_pinv(ch, 64, Bh, Bh_pinv);
    solve_pinv(cn, 32, Bn, Bn_pinv);

    static double sh[VOCAB][64], sn[VOCAB][32];
    std::memset(sh, 0, sizeof(sh)); std::memset(sn, 0, sizeof(sn));
    static const int SIL_IDS[] = {0,1,2,3,4,5,6,7,36};
    for (int id : SIL_IDS) { for (int m = 0; m < 64; m++) sh[id][m] = -5.5; for (int m = 0; m < 32; m++) sn[id][m] = -4.5; }
    static const double VF[5][3] = {{820,1400,2850},{320,2550,3300},{370,1450,2650},{540,2150,2950},{520,980,2750}};
    for (int v = 0; v < 5; v++) {
        int vid = 8 + v;
        for (int m = 0; m < 64; m++) {
            sh[vid][m] = 1.6 - 3.6 * mh_n[m] + bump(hz_h[m], VF[v][0], 0.065, 2.2) + bump(hz_h[m], VF[v][1], 0.075, 1.7) + bump(hz_h[m], VF[v][2], 0.08, 0.9);
            sh[vid + 5][m] = -4.0;
        }
        for (int m = 0; m < 32; m++) {
            sn[vid][m] = -1.8 + 0.8 * mn_n[m] + bump(hz_n[m], VF[v][1], 0.12, 0.7);
            sn[vid + 5][m] = -1.2 + 1.2 * mn_n[m] + bump(hz_n[m], VF[v][1], 0.12, 1.4) + bump(hz_n[m], VF[v][2], 0.12, 1.0);
        }
    }
    static const int NAS[] = {24,28,35,45,46};
    for (int id : NAS) {
        for (int m = 0; m < 64; m++) sh[id][m] = 1.0 - 4.8 * mh_n[m] + bump(hz_h[m], 300, 0.08, 2.2) + bump(hz_h[m], 1200, 0.10, 0.8);
        for (int m = 0; m < 32; m++) sn[id][m] = -2.8 - 0.5 * mn_n[m];
    }
    static const int LIQ[] = {29,30,31,47};
    for (int id : LIQ) {
        for (int m = 0; m < 64; m++) sh[id][m] = 0.8 - 3.8 * mh_n[m] + bump(hz_h[m], 420, 0.09, 1.5) + bump(hz_h[m], 1650, 0.11, 1.1);
        for (int m = 0; m < 32; m++) sn[id][m] = -2.2 + 0.3 * mn_n[m];
    }
    static const int VST[] = {19,21,23,26,33,34,41,43,50,52};
    for (int id : VST) {
        double ff = (id == 21) ? 5200.0 : ((id == 33) ? 3600.0 : 2200.0);
        for (int m = 0; m < 64; m++) sh[id][m] = -0.8 - 4.2 * mh_n[m] + bump(hz_h[m], 280, 0.09, 1.6);
        for (int m = 0; m < 32; m++) sn[id][m] = -1.6 + bump(hz_n[m], ff, 0.14, 1.8);
    }
    static const int UST[] = {18,22,27,40,44,49,51};
    for (int id : UST) {
        double bf = (id==18||id==40||id==51) ? 2600.0 : ((id==22||id==49) ? 4200.0 : 1500.0);
        for (int m = 0; m < 64; m++) sh[id][m] = -4.2;
        for (int m = 0; m < 32; m++) sn[id][m] = -1.4 + bump(hz_n[m], bf, 0.16, 1.8);
    }
    struct FC { int id; double cf; };
    static const FC FRICS[] = {{20,6800},{39,6200},{37,3800},{38,4000},{25,2200},{42,3200},{32,2600},{48,3000}};
    for (const auto& fc : FRICS) {
        for (int m = 0; m < 64; m++) sh[fc.id][m] = -4.6;
        for (int m = 0; m < 32; m++) sn[fc.id][m] = -1.0 + 1.0 * mn_n[m] + bump(hz_n[m], fc.cf, 0.15, 2.8);
    }

    prior_h.resize(VOCAB * ch); prior_n.resize(VOCAB * cn);
    for (int k = 0; k < ch; k++) {
        double mean = 0;
        for (int id = 0; id < VOCAB; id++) {
            double acc = 0; for (int m = 0; m < 64; m++) acc += sh[id][m] * Bh_pinv[k * 64 + m];
            prior_h[id * ch + k] = (float)acc; mean += acc;
        }
        mean /= VOCAB;
        for (int id = 0; id < VOCAB; id++) prior_h[id * ch + k] -= (float)mean;
    }
    for (int k = 0; k < cn; k++) {
        double mean = 0;
        for (int id = 0; id < VOCAB; id++) {
            double acc = 0; for (int m = 0; m < 32; m++) acc += sn[id][m] * Bn_pinv[k * 32 + m];
            prior_n[id * cn + k] = (float)acc; mean += acc;
        }
        mean /= VOCAB;
        for (int id = 0; id < VOCAB; id++) prior_n[id * cn + k] -= (float)mean;
    }
}

// ---------------- Model Architecture & Loader (K2FN, K2V2 & A5V2 <= 768 B!) ----------------
struct ArchCfg { bool sep; int D, eh, dh, el, dl, ek, dk, gb_r, ch, cn, n_phase; };

struct Model {
    ArchCfg c;
    bool has_prior = false;
    float durb[2], f0_bias, f0_tau[2], alpha_prior[2];
    float mcep_mean[40], glottal_phase[16], f0_lin[N_PROS * 3], dur_lin[N_PROS * 2];
    float base_dur[N_BASE];
    Vec<float> in_proj, dw, w1, w2, edw, ew1, ew2, ddw, dw1, dw2, gb_u, gb_v, pos, out_v, out_n, dur_w, f0_h, f0_d;
    Vec<float> prior_h, prior_n;

    bool load_mem(const uint8_t* raw, int sz) {
        if (!raw || sz < 32) return false;
        const uint8_t* data = raw;
        has_prior = false; alpha_prior[0] = alpha_prior[1] = 0.0f;

        bool is_fn = (std::memcmp(data, "K2FN", 4) == 0);
        bool is_v2 = (std::memcmp(data, "K2V2", 4) == 0);
        bool is_a5 = (std::memcmp(data, "A5V2", 4) == 0);
        if (!is_fn && !is_v2 && !is_a5) return false;
        int aid = data[4];
        if (aid < 0 || aid >= 3) return false;

        if (is_a5) {
            static const ArchCfg A5_CFG[3] = {
                {false, 12, 20, 20, 4, 8, 7, 7, 3, 18, 10, 12}, // B1_512b_opt_d12 (507 B)
                {false, 14, 24, 24, 4, 8, 7, 7, 4, 20, 10, 12}, // B2_640b_opt_d14 (638 B)
                {false, 16, 28, 28, 4, 8, 7, 7, 4, 20, 12, 12}, // B3_768b_opt_d16 (754 B)
            };
            c = A5_CFG[aid];
            int at = 5;
            durb[0] = f16_to_f32(rd_u16(data, at));
            durb[1] = f16_to_f32(rd_u16(data, at));
            f0_bias = f16_to_f32(rd_u16(data, at));
            float mcep_dc[2] = { f16_to_f32(rd_u16(data, at)), f16_to_f32(rd_u16(data, at)) };
            f0_tau[0] = (float)(int8_t)data[at++] * (4.0f / 127.0f);
            f0_tau[1] = (float)(int8_t)data[at++] * (4.0f / 127.0f);
            alpha_prior[0] = (float)(int8_t)data[at++] * (1.5f / 127.0f);
            alpha_prior[1] = (float)(int8_t)data[at++] * (1.5f / 127.0f);
            if (alpha_prior[0] < -1.5f) alpha_prior[0] = -1.5f; else if (alpha_prior[0] > 1.5f) alpha_prior[0] = 1.5f;
            if (alpha_prior[1] < -1.5f) alpha_prior[1] = -1.5f; else if (alpha_prior[1] > 1.5f) alpha_prior[1] = 1.5f;
            float psc = f16_to_f32(rd_u16(data, at));
            for (int i = 0; i < 12; i += 2) {
                uint8_t b = data[at++];
                glottal_phase[i]     = (float)((int)(b & 0x0F) - 8) * psc;
                glottal_phase[i + 1] = (float)((int)((b >> 4) & 0x0F) - 8) * psc;
            }

            int D = c.D, H = c.dh, nl = c.el + c.dl, pr_r = 4;
            Vec<float> mcep_ac, art_proj, pros_u, pros_v;
            mcep_ac.resize(c.ch + c.cn);
            dw.resize(D * c.dk); w1.resize(D * H); w2.resize(H * D);
            gb_u.resize(nl * 2 * c.gb_r); gb_v.resize(c.gb_r * D); pos.resize(4 * D);
            dur_w.resize(D * 2); f0_h.resize(D * 3); f0_d.resize(D);
            art_proj.resize(N_ART * D); pros_u.resize(N_PROS * pr_r); pros_v.resize(pr_r * D);
            out_v.resize(D * c.ch); out_n.resize(D * c.cn);

            struct TDescA5 { float* dst; int d0, d1, d2, grp, dim; };
            Vec<TDescA5> ts;
            // Group 0 (dense heads)
            ts.push({mcep_ac.d, c.ch + c.cn, 1, 1, 0, -1});
            ts.push({base_dur, N_BASE, 1, 1, 0, -1});
            ts.push({f0_lin, N_PROS, 3, 1, 0, -1});
            ts.push({dur_lin, N_PROS, 2, 1, 0, -1});
            ts.push({dw.d, D, 1, c.dk, 0, -1});
            ts.push({gb_u.d, nl * 2, c.gb_r, 1, 0, -1});
            ts.push({gb_v.d, c.gb_r, D, 1, 0, -1});
            ts.push({pos.d, 4, D, 1, 0, -1});
            ts.push({dur_w.d, D, 2, 1, 0, -1});
            ts.push({f0_h.d, D, 3, 1, 0, -1});
            ts.push({f0_d.d, D, 1, 1, 0, -1});
            // Group 1 (sparse matrices)
            ts.push({art_proj.d, N_ART, D, 1, 1, -1});
            ts.push({pros_u.d, N_PROS, pr_r, 1, 1, -1});
            ts.push({pros_v.d, pr_r, D, 1, 1, -1});
            ts.push({w1.d, D, H, 1, 1, -1});
            ts.push({w2.d, H, D, 1, 1, -1});
            ts.push({out_v.d, D, c.ch, 1, 1, 0});
            ts.push({out_n.d, D, c.cn, 1, 1, -1});

            Vec<int> sc_off;
            Vec<float> scales;
            int n_syms[2] = {0, 0};
            for (int t = 0; t < ts.n; t++) {
                sc_off.push(scales.n);
                int nsc = (ts[t].dim < 0) ? 1 : (ts[t].d1 * ts[t].d2);
                for (int k = 0; k < nsc; k++) scales.push(std::exp((float)(int8_t)data[at++] * LOG_STEP_B));
                n_syms[ts[t].grp] += ts[t].d0 * ts[t].d1 * ts[t].d2;
            }
            uint8_t p0_0 = data[at++], b_0 = data[at++], p0_1 = data[at++], b_1 = data[at++];
            int len0 = (int)rd_u16(data, at);
            int64_t cdf0[N_SYM + 1], cdf1[N_SYM + 1];
            build_cdf(p0_0, b_0, cdf0); build_cdf(p0_1, b_1, cdf1);
            Vec<int16_t> syms0, syms1;
            syms0.resize(n_syms[0]); syms1.resize(n_syms[1]);
            range_decode(data + at, len0, n_syms[0], cdf0, syms0.d);
            range_decode(data + at + len0, sz - at - len0, n_syms[1], cdf1, syms1.d);

            int sp[2] = {0, 0};
            for (int t = 0; t < ts.n; t++) {
                const TDescA5& td = ts[t];
                const float* sc = scales.d + sc_off[t];
                const int16_t* sy = (td.grp == 0) ? syms0.d : syms1.d;
                int cnt = td.d0 * td.d1 * td.d2;
                for (int idx = 0; idx < cnt; idx++) {
                    float s = (td.dim < 0) ? sc[0] : sc[idx % (td.d1 * td.d2)];
                    td.dst[idx] = (float)sy[sp[td.grp]++] * s;
                }
            }
            // Fold [art_proj; pros_u @ pros_v] into in_proj (zero runtime branch!)
            in_proj.resize((N_ART + N_PROS) * D);
            std::memcpy(in_proj.d, art_proj.d, (size_t)(N_ART * D) * sizeof(float));
            for (int i = 0; i < N_PROS; i++)
                for (int d = 0; d < D; d++) {
                    float s = 0; for (int r = 0; r < pr_r; r++) s += pros_u[i * pr_r + r] * pros_v[r * D + d];
                    in_proj[(N_ART + i) * D + d] = s;
                }
            // Fold mcep_ac * scale_mu + mcep_dc into mcep_mean
            for (int k = 0; k < c.ch; k++) {
                float sc = (k == 0) ? 3.0f : (1.5f / (1.0f + 0.25f * (float)k));
                mcep_mean[k] = mcep_ac[k] * sc + (k == 0 ? mcep_dc[0] : 0.0f);
            }
            for (int k = 0; k < c.cn; k++) {
                float sc = (k == 0) ? 2.5f : (1.2f / (1.0f + 0.28f * (float)k));
                mcep_mean[c.ch + k] = mcep_ac[c.ch + k] * sc + (k == 0 ? mcep_dc[1] : 0.0f);
            }
            build_analytic_spectral_prior(c.ch, c.cn, prior_h, prior_n);
            has_prior = true;
            return true;
        }

        static const ArchCfg FN_CFG[3] = {
            {false, 24, 52, 52, 4, 8, 7, 7, 6, 24, 12, 16}, // S1_20kb_dense_d24
            {true,  22, 28, 48, 4, 8, 5, 7, 6, 24, 12, 16}, // S2_20kb_sep_d22
            {false, 22, 42, 42, 4, 8, 7, 7, 5, 22, 12, 16}, // S3_15kb_dense_d22
        };
        static const ArchCfg V2_CFG[3] = {
            {false, 24, 52, 52, 4, 8, 7, 7, 6, 24, 12, 8},  // M1_20kb_dense_d24
            {false, 26, 60, 60, 4, 8, 7, 7, 7, 24, 12, 8},  // M2_20kb_shared_d26
            {true,  22, 28, 48, 4, 8, 5, 7, 6, 24, 12, 8},  // M3_20kb_sep_d22
        };
        c = is_fn ? FN_CFG[aid] : V2_CFG[aid];

        int at = 5;
        durb[0] = f16_to_f32(rd_u16(data, at));
        durb[1] = f16_to_f32(rd_u16(data, at));
        f0_bias = f16_to_f32(rd_u16(data, at));
        f0_tau[0] = (float)(int8_t)data[at++] * (4.0f / 127.0f);
        f0_tau[1] = (float)(int8_t)data[at++] * (4.0f / 127.0f);
        unpack_i8(data, at, mcep_mean, c.ch + c.cn);
        unpack_i8(data, at, glottal_phase, c.n_phase);
        unpack_i8(data, at, f0_lin, N_PROS * 3);
        unpack_i8(data, at, dur_lin, N_PROS * 2);

        // Tensor descriptor list in exact export_bytes order
        struct TDesc { float* dst; int d0, d1, d2, dim; };
        int D = c.D, eh = c.eh, dh = c.dh, nl = c.el + c.dl;
        in_proj.resize((N_ART + N_PROS) * D);
        gb_u.resize(nl * 2 * c.gb_r); gb_v.resize(c.gb_r * D); pos.resize(4 * D);
        out_v.resize(D * c.ch); out_n.resize(D * c.cn);
        dur_w.resize(D * 2); f0_h.resize(D * 3); f0_d.resize(D);
        Vec<TDesc> ts;
        ts.push({base_dur, N_BASE, 1, 1, -1});
        ts.push({in_proj.d, N_ART + N_PROS, D, 1, 0});
        if (c.sep) {
            edw.resize(D * c.ek); ew1.resize(D * eh); ew2.resize(eh * D);
            ddw.resize(D * c.dk); dw1.resize(D * dh); dw2.resize(dh * D);
            ts.push({edw.d, D, 1, c.ek, 2}); ts.push({ew1.d, D, eh, 1, -1}); ts.push({ew2.d, eh, D, 1, 0});
            ts.push({ddw.d, D, 1, c.dk, 2}); ts.push({dw1.d, D, dh, 1, -1}); ts.push({dw2.d, dh, D, 1, 0});
        } else {
            dw.resize(D * c.dk); w1.resize(D * dh); w2.resize(dh * D);
            ts.push({dw.d, D, 1, c.dk, 2}); ts.push({w1.d, D, dh, 1, -1}); ts.push({w2.d, dh, D, 1, 0});
        }
        ts.push({gb_u.d, nl * 2, c.gb_r, 1, -1}); ts.push({gb_v.d, c.gb_r, D, 1, -1});
        ts.push({pos.d, 4, D, 1, -1});
        ts.push({out_v.d, D, c.ch, 1, 0}); ts.push({out_n.d, D, c.cn, 1, 0});
        ts.push({dur_w.d, D, 2, 1, 0}); ts.push({f0_h.d, D, 3, 1, 0}); ts.push({f0_d.d, D, 1, 1, -1});

        // Read per-tensor / per-channel int8 log_steps
        Vec<int> sc_off;
        Vec<float> scales;
        int n_syms = 0;
        for (int t = 0; t < ts.n; t++) {
            sc_off.push(scales.n);
            int nsc = (ts[t].dim < 0) ? 1 : (ts[t].dim == 0 ? ts[t].d1 * ts[t].d2 : ts[t].d0 * ts[t].d1);
            for (int k = 0; k < nsc; k++) scales.push(std::exp((float)(int8_t)data[at++] * LOG_STEP_B));
            n_syms += ts[t].d0 * ts[t].d1 * ts[t].d2;
        }
        uint8_t p0_b = data[at++], beta_b = data[at++];
        int64_t cdf[N_SYM + 1];
        build_cdf(p0_b, beta_b, cdf);
        Vec<int16_t> syms; syms.resize(n_syms);
        range_decode(data + at, sz - at, n_syms, cdf, syms.d);

        int sp = 0;
        for (int t = 0; t < ts.n; t++) {
            const TDesc& td = ts[t];
            const float* sc = scales.d + sc_off[t];
            int cnt = td.d0 * td.d1 * td.d2;
            for (int idx = 0; idx < cnt; idx++) {
                float s;
                if (td.dim < 0) s = sc[0];
                else if (td.dim == 0) s = sc[idx % (td.d1 * td.d2)];
                else s = sc[idx / td.d2]; // dim == 2 -> (d0, 1, d2) -> channel idx / d2
                td.dst[idx] = (float)syms[sp++] * s;
            }
        }
        return true;
    }

#ifndef AWA_WASM
    bool load(const char* path) {
        FILE* fp = std::fopen(path, "rb");
        if (!fp) return false;
        std::fseek(fp, 0, SEEK_END);
        long sz = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        Vec<uint8_t> data; data.resize((int)sz);
        if ((long)std::fread(data.d, 1, (size_t)sz, fp) != sz) { std::fclose(fp); return false; }
        std::fclose(fp);
        return load_mem(data.d, (int)sz);
    }
#endif
};

// ---------------- Neural Forward Pass (ConvNeXt Stack + Dual-Scale F0 + Mel-DCT) ----------------
// Modified for Lyren Tiny ML. The full-dialect kernels share our memory.
extern "C" {
float dot(const float*, int, const float*, int, int, int, float);
float depth(const float*, int, const float*, int, int, int, int, int, float);
float pitch(float, float, float, float, float);
void butterflies(double*, int, double*, int, int, int, double, double, double, double);
}

static void rms_norm(float* x, int T, int D) {
    for (int t = 0; t < T; t++) {
        float* v = x + t * D;
        float s = 0.0f;
        s = dot(v, D, v, D, 1, 0, 0);
        float inv = 1.0f / std::sqrt(s / (float)D + 1.2e-7f);
        for (int d = 0; d < D; d++) v[d] *= inv;
    }
}

static void run_stack(float* h, int T, int D, int H, int ksz, int loop_off, int loops, int n_loops,
                      const float* gb, const float* dw, const float* w1, const float* w2) {
    Vec<float> r, c, a;
    r.resize(T * D); c.resize(T * D); a.resize(H);
    int hk = ksz / 2;
    for (int l = 0; l < loops; l++) {
        int dil = 1 << (l % 3);
        const float* g = gb + (loop_off + l) * D;
        const float* b = gb + (n_loops + loop_off + l) * D;
        for (int t = 0; t < T; t++) {
            const float* ht = h + t * D;
            float s = 0.0f;
            s = dot(ht, D, ht, D, 1, 0, 0);
            float inv = 1.0f / std::sqrt(s / (float)D + 1.2e-7f);
            float* rt = r.d + t * D;
            for (int d = 0; d < D; d++) rt[d] = ht[d] * inv * (1.0f + g[d]) + b[d];
        }
        for (int t = 0; t < T; t++) {
            float* ct = c.d + t * D;
            for (int d = 0; d < D; d++) {
                ct[d] = depth(r.d + d, T * D - d, dw + d * ksz, ksz, D, t, dil, 0, 0);
            }
            for (int j = 0; j < H; j++) {
                float acc = dot(ct, D, w1 + j, D * H - j, H, 0, 0);
                a[j] = acc > 0.0f ? acc : 0.0f;
            }
            float* ht = h + t * D;
            for (int d = 0; d < D; d++) {
                ht[d] += dot(a.d, H, w2 + d, H * D - d, D, 0, 0);
            }
        }
    }
    rms_norm(h, T, D);
}

// ---------------- Radix-2 Cooley-Tukey FFT & Minimum-Phase 24kHz Vocoder ----------------
static void fft(double* re, double* im, int n, bool inv) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            double tr = re[i]; re[i] = re[j]; re[j] = tr;
            double ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = (inv ? 2.0 : -2.0) * PI / len;
        double wr0 = std::cos(ang), wi0 = std::sin(ang);
        for (int i = 0; i < n; i += len) {
            butterflies(re + i, len, im + i, len, 0, len / 2, wr0, wi0, 1, 0);
        }
    }
    if (inv) {
        double s = 1.0 / n;
        for (int i = 0; i < n; i++) { re[i] *= s; im[i] *= s; }
    }
}

static void shape_ola(const double* src, int len, int n, int hop, const double* cep_all, int n_frames, double* out) {
    int h = n / 2;
    Vec<double> w, pad, acc, wsum;
    w.resize(n); pad.resize(n_frames * hop + n + h);
    acc.resize(len + 2 * n); wsum.resize(len + 2 * n);
    for (int i = 0; i < n; i++) w[i] = 0.5 - 0.5 * std::cos(2.0 * PI * i / n);
    std::memcpy(pad.d + h, src, (size_t)len * sizeof(double));

    double xr[512], xi[512], cr[512], ci[512];
    for (int j = 0; j < n_frames; j++) {
        int at = j * hop;
        for (int i = 0; i < n; i++) { xr[i] = pad[at + i] * w[i]; xi[i] = 0.0; }
        fft(xr, xi, n, false);
        const double* cj = cep_all + (size_t)j * n;
        for (int i = 0; i < n; i++) { cr[i] = cj[i]; ci[i] = 0.0; }
        fft(cr, ci, n, false);
        for (int k = 0; k <= h; k++) {
            double g = std::exp(cr[k] < -14.0 ? -14.0 : (cr[k] > 6.0 ? 6.0 : cr[k]));
            double ph = ci[k];
            double hr = g * std::cos(ph), hi = g * std::sin(ph);
            double yr = xr[k] * hr - xi[k] * hi;
            double yi = xr[k] * hi + xi[k] * hr;
            if (k == 0 || k == h) yi = 0.0;
            xr[k] = yr; xi[k] = yi;
            if (k > 0 && k < h) { xr[n - k] = yr; xi[n - k] = -yi; }
        }
        fft(xr, xi, n, true);
        for (int i = 0; i < n; i++) { acc[at + i] += xr[i] * w[i]; wsum[at + i] += w[i] * w[i]; }
    }
    for (int i = 0; i < len; i++) out[i] += acc[h + i] / (wsum[h + i] > 1e-12 ? wsum[h + i] : 1e-12);
}

static void minphase_cep(const double* logmag, int n_fft, double* cep_out) {
    int h = n_fft / 2;
    double re[512], im[512];
    for (int k = 0; k <= h; k++) {
        double v = logmag[k] < -14.0 ? -14.0 : (logmag[k] > 6.0 ? 6.0 : logmag[k]);
        re[k] = v; im[k] = 0.0;
        if (k > 0 && k < h) { re[n_fft - k] = v; im[n_fft - k] = 0.0; }
    }
    fft(re, im, n_fft, true);
    std::memset(cep_out, 0, (size_t)n_fft * sizeof(double));
    cep_out[0] = re[0];
    for (int k = 1; k < h; k++) cep_out[k] = 2.0 * re[k];
    cep_out[h] = re[h];
}

static void vocode_pcm(const float* logf0, const double* spec_h, const double* spec_n, int T,
                       const float* phase, int n_phase, int end0, int end1, Vec<float>& pcm) {
    int n_samp = T * HOP;
    Vec<double> f0_log, pulse, out;
    f0_log.resize(T); pulse.resize(n_samp); out.resize(n_samp);
    for (int t = 0; t < T; t++) {
        double hz = 200.0 * std::exp((double)logf0[t]);
        if (hz < 50.0) hz = 50.0; else if (hz > 1100.0) hz = 1100.0;
        f0_log[t] = std::log(hz);
    }
    double ph = 0.0;
    for (int t = 0; t < T; t++) {
        double a = f0_log[t], b = f0_log[t + 1 < T ? t + 1 : T - 1];
        for (int j = 0; j < HOP; j++) {
            double f = std::exp(a + (b - a) * ((double)j / HOP));
            ph += f / (double)SR;
            ph -= std::floor(ph);
            double th = 2.0 * PI * ph;
            double h = 0.47 * SR / f; if (h < 1.0) h = 1.0;
            double nh = std::floor(h);
            double d = 2.0 * std::sin(th * 0.5);
            double s = (std::fabs(d) < 1e-6) ? nh : (std::sin((nh + 0.5) * th) / d - 0.5);
            pulse[t * HOP + j] = (s + (h - nh) * std::cos((nh + 1.0) * th)) * std::sqrt(2.0 / h);
        }
    }
    // Harmonic minphase + 16-coeff loud glottal phase dispersion
    int nhf = n_samp / 128 + 3;
    Vec<double> cep_h; cep_h.resize(nhf * N_FFT_H);
    double lm_h[N_BINS_H];
    for (int j = 0; j < nhf; j++) {
        int s = j < 2 * T - 1 ? j : 2 * T - 1;
        int p = s >> 1, q = ((s + 1) >> 1) < T - 1 ? ((s + 1) >> 1) : T - 1;
        for (int k = 0; k < N_BINS_H; k++) lm_h[k] = 0.5 * (spec_h[(size_t)p * N_BINS_H + k] + spec_h[(size_t)q * N_BINS_H + k]);
        double* ch = cep_h.d + (size_t)j * N_FFT_H;
        minphase_cep(lm_h, N_FFT_H, ch);
        for (int i = 0; i < n_phase; i++) {
            double val = (double)phase[i] / (1.0 + (double)(i + 1) / 4.0);
            ch[1 + i] -= val;
            ch[N_FFT_H - 1 - i] += val;
        }
    }
    shape_ola(pulse.d, n_samp, N_FFT_H, 128, cep_h.d, nhf, out.d);

    // SplitMix64 Gaussian noise -> minimum-phase noise filter
    Vec<double> nsrc; nsrc.resize(n_samp);
    uint64_t st = 0;
    auto next_u = [&]() -> double {
        st += 0x9E3779B97F4A7C15ULL;
        uint64_t z = st;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return (double)((z ^ (z >> 31)) >> 11) / (double)(1ULL << 53);
    };
    for (int i = 0; i < n_samp; i += 2) {
        double u1 = next_u(), u2 = next_u();
        double r = std::sqrt(-2.0 * std::log(1.0 - u1 > 1e-16 ? 1.0 - u1 : 1e-16));
        double a = 2.0 * PI * u2;
        nsrc[i] = r * std::cos(a);
        if (i + 1 < n_samp) nsrc[i + 1] = r * std::sin(a);
    }
    int nnf = n_samp / 64 + 3;
    Vec<double> cep_n; cep_n.resize(nnf * N_FFT_N);
    for (int j = 0; j < nnf; j++) {
        int pn = (j < 4 * T - 1 ? j : 4 * T - 1) >> 2;
        minphase_cep(spec_n + (size_t)pn * N_BINS_N, N_FFT_N, cep_n.d + (size_t)j * N_FFT_N);
    }
    shape_ola(nsrc.d, n_samp, N_FFT_N, 64, cep_n.d, nnf, out.d);

    // Cosine fade-in/out & loudness leveling (-18 dB)
    double a = end0 * HOP / 4.0; if (a < 1.0) a = 1.0;
    double b = end1 * HOP / 4.0; if (b < 1.0) b = 1.0;
    for (int i = 0; i < n_samp; i++) {
        double t1 = ((double)i - a) / a; if (t1 < 0) t1 = 0; else if (t1 > 1) t1 = 1;
        double t2 = ((double)n_samp - b - (double)i) / b; if (t2 < 0) t2 = 0; else if (t2 > 1) t2 = 1;
        out[i] *= (0.5 - 0.5 * std::cos(PI * t1)) * (0.5 - 0.5 * std::cos(PI * t2));
    }
    int nc = n_samp / 480;
    double top = -1e9;
    Vec<double> dbs; dbs.resize(nc);
    for (int c = 0; c < nc; c++) {
        double s = 0; for (int k = 0; k < 480; k++) { double v = out[c * 480 + k]; s += v * v; }
        dbs[c] = 10.0 * std::log10(s / 480.0 + 1e-10);
        if (dbs[c] > top) top = dbs[c];
    }
    double msum = 0; int mcnt = 0;
    for (int c = 0; c < nc; c++) if (dbs[c] > top - 25.0) { msum += dbs[c]; mcnt++; }
    double mean_db = mcnt ? (msum / mcnt) : -100.0;
    double g = std::pow(10.0, (-18.0 - mean_db) / 20.0);
    if (g < 0.5) g = 0.5; else if (g > 2.5) g = 2.5;
    double pk = 0;
    for (int i = 0; i < n_samp; i++) { out[i] *= g; if (std::fabs(out[i]) > pk) pk = std::fabs(out[i]); }
    if (pk > 0.97) { double sc = 0.97 / pk; for (int i = 0; i < n_samp; i++) out[i] *= sc; }
    pcm.resize(n_samp);
    for (int i = 0; i < n_samp; i++) {
        double v = out[i]; if (v < -0.99) v = -0.99; else if (v > 0.99) v = 0.99;
        pcm[i] = (float)v;
    }
}

#ifndef AWA_WASM
static bool write_wav(const char* path, const float* pcm, int n) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    uint32_t dsz = (uint32_t)n * 2, rsz = 36 + dsz, sr = SR, br = SR * 2, fmt = 16;
    uint16_t pcm_t = 1, ch = 1, ba = 2, bps = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&rsz, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmt, 4, 1, f); std::fwrite(&pcm_t, 2, 1, f); std::fwrite(&ch, 2, 1, f);
    std::fwrite(&sr, 4, 1, f); std::fwrite(&br, 4, 1, f); std::fwrite(&ba, 2, 1, f); std::fwrite(&bps, 2, 1, f);
    std::fwrite("data", 1, 4, f); std::fwrite(&dsz, 4, 1, f);
    Vec<int16_t> buf; buf.resize(n);
    for (int i = 0; i < n; i++) {
        float v = pcm[i]; if (v < -1.0f) v = -1.0f; else if (v > 1.0f) v = 1.0f;
        buf[i] = (int16_t)(v * 32767.0f);
    }
    std::fwrite(buf.d, 2, (size_t)n, f);
    std::fclose(f);
    return true;
}
#endif

static bool synthesize_pcm(const Model& M, const char* text, Vec<float>& pcm) {
    Vec<int> ids, pit;
    if (!text_to_ids_pit(text, ids, pit)) return false;
    int L = ids.n, D = M.c.D, nl = M.c.el + M.c.dl;

    float art[VOCAB][N_ART], bd56[VOCAB];
    build_articulatory(art);
    expand_base_dur(M.base_dur, bd56);
    Vec<float> pros; pros.resize(L * N_PROS);
    compute_prosody_v2(ids.d, pit.d, L, pros.d);

    // gb_mat = gb_u (2*nl, gb_r) @ gb_v (gb_r, D)
    Vec<float> gb; gb.resize(2 * nl * D);
    for (int i = 0; i < 2 * nl; i++)
        for (int d = 0; d < D; d++) {
            float s = 0;
            for (int r = 0; r < M.c.gb_r; r++) s += M.gb_u[i * M.c.gb_r + r] * M.gb_v[r * D + d];
            gb[i * D + d] = s;
        }

    // Encoder input: rn([art[ids], pros] @ in_proj)
    Vec<float> h; h.resize(L * D);
    for (int i = 0; i < L; i++) {
        const float* ai = art[ids[i]];
        const float* pi = pros.d + i * N_PROS;
        for (int d = 0; d < D; d++) {
            float s = 0;
            for (int j = 0; j < N_ART; j++) s += ai[j] * M.in_proj[j * D + d];
            for (int j = 0; j < N_PROS; j++) s += pi[j] * M.in_proj[(N_ART + j) * D + d];
            h[i * D + d] = s;
        }
    }
    rms_norm(h.d, L, D);
    if (M.c.sep) run_stack(h.d, L, D, M.c.eh, M.c.ek, 0, M.c.el, nl, gb.d, M.edw.d, M.ew1.d, M.ew2.d);
    else         run_stack(h.d, L, D, M.c.dh, M.c.dk, 0, M.c.el, nl, gb.d, M.dw.d,  M.w1.d,  M.w2.d);

    // Durations
    Vec<int> dur, end; dur.resize(L); end.resize(L);
    int T = 0;
    for (int i = 0; i < L; i++) {
        float d0 = bd56[ids[i]] + M.durb[0], d1 = M.durb[1];
        for (int d = 0; d < D; d++) { d0 += h[i * D + d] * M.dur_w[d * 2]; d1 += h[i * D + d] * M.dur_w[d * 2 + 1]; }
        for (int j = 0; j < N_PROS; j++) { d0 += pros[i * N_PROS + j] * M.dur_lin[j * 2]; d1 += pros[i * N_PROS + j] * M.dur_lin[j * 2 + 1]; }
        bool on = (ids[i] == 1 || ids[i] == 2 || ids[i] == 4 || ids[i] >= 8 || d1 > 0.0f);
        float c0 = d0 < 0.0f ? 0.0f : (d0 > 6.0f ? 6.0f : d0);
        int di = on ? (int)std::llround(std::expm1(c0)) : 0;
        if (on && di < 1) di = 1;
        dur[i] = di; T += di; end[i] = T;
    }
    if (T <= 0) return false;

    // Expand to frame level + x_pos
    Vec<int> ix; ix.resize(T);
    Vec<float> hd, f0_macro, x_r0, x_r1;
    hd.resize(T * D); f0_macro.resize(T); x_r0.resize(T); x_r1.resize(T);
    int cur = 0;
    for (int i = 0; i < L; i++) {
        int di = dur[i];
        for (int off = 0; off < di; off++, cur++) {
            ix[cur] = i;
            float rel = ((float)off + 0.5f) / (float)di;
            float edge = (float)(off < di - 1 - off ? off : di - 1 - off);
            if (edge > 8.0f) edge = 8.0f;
            float xp[4] = { rel, 1.0f - rel, std::log1p((float)di) * 0.25f, edge * 0.125f };
            x_r0[cur] = rel; x_r1[cur] = 1.0f - rel;
            for (int d = 0; d < D; d++) {
                float s = h[i * D + d];
                for (int k = 0; k < 4; k++) s += xp[k] * M.pos[k * D + d];
                hd[cur * D + d] = s;
            }
        }
    }
    rms_norm(hd.d, T, D);
    if (M.c.sep) run_stack(hd.d, T, D, M.c.dh, M.c.dk, M.c.el, M.c.dl, nl, gb.d, M.ddw.d, M.dw1.d, M.dw2.d);
    else         run_stack(hd.d, T, D, M.c.dh, M.c.dk, M.c.el, M.c.dl, nl, gb.d, M.dw.d,  M.w1.d,  M.w2.d);

    // Dual-scale F0: Bezier macro + asymmetric exp smoothing + frame micro-prosody (hd @ f0_d)
    Vec<float> f0_q; f0_q.resize(L * 3);
    for (int i = 0; i < L; i++) {
        for (int k = 0; k < 3; k++) {
            float s = 0;
            for (int j = 0; j < N_PROS; j++) s += pros[i * N_PROS + j] * M.f0_lin[j * 3 + k];
            for (int d = 0; d < D; d++) s += h[i * D + d] * M.f0_h[d * 3 + k];
            f0_q[i * 3 + k] = s;
        }
    }
    for (int t = 0; t < T; t++) {
        const float* fq = f0_q.d + ix[t] * 3;
        float r0 = x_r0[t], r1 = x_r1[t];
        f0_macro[t] = pitch(r0, r1, fq[0], fq[1], fq[2]);
    }
    auto softplus_clamp = [](float x) {
        float v = (x > 20.0f) ? x : std::log1p(std::exp(x));
        return v < 0.15f ? 0.15f : (v > 5.0f ? 5.0f : v);
    };
    float tf = softplus_clamp(M.f0_tau[0]), tb = softplus_clamp(M.f0_tau[1]);
    float kern[11], ksum = 0;
    for (int k = 0; k < 5; k++) { kern[k] = std::exp(-(float)(5 - k) / tf); ksum += kern[k]; }
    kern[5] = 1.0f; ksum += 1.0f;
    for (int k = 0; k < 5; k++) { kern[6 + k] = std::exp(-(float)(k + 1) / tb); ksum += kern[6 + k]; }
    for (int k = 0; k < 11; k++) kern[k] /= ksum;

    Vec<float> f0; f0.resize(T);
    for (int t = 0; t < T; t++) {
        float sm = 0;
        for (int k = 0; k < 11; k++) {
            int s = t + k - 5;
            if (s >= 0 && s < T) sm += f0_macro[s] * kern[k];
        }
        float fd = 0;
        for (int d = 0; d < D; d++) fd += hd[t * D + d] * M.f0_d[d];
        f0[t] = sm + fd + M.f0_bias;
    }

    // 0-byte Mel-DCT projection -> log-magnitude spectra (spec_h: T x 257, spec_n: T x 129)
    int ch = M.c.ch, cn = M.c.cn;
    Vec<double> Bh, Bn, spec_h, spec_n;
    Bh.resize(ch * N_BINS_H); Bn.resize(cn * N_BINS_N);
    spec_h.resize(T * N_BINS_H); spec_n.resize(T * N_BINS_N);
    double mel_max = std::log1p(12000.0 / 700.0);
    for (int b = 0; b < N_BINS_H; b++) {
        double th = (std::log1p((12000.0 * b / (N_BINS_H - 1)) / 700.0) / mel_max) * PI;
        for (int k = 0; k < ch; k++) Bh[k * N_BINS_H + b] = std::cos((double)k * th);
    }
    for (int b = 0; b < N_BINS_N; b++) {
        double th = (std::log1p((12000.0 * b / (N_BINS_N - 1)) / 700.0) / mel_max) * PI;
        for (int k = 0; k < cn; k++) Bn[k * N_BINS_N + b] = std::cos((double)k * th);
    }
    float zh[32], zn[16];
    for (int t = 0; t < T; t++) {
        const float* hdt = hd.d + t * D;
        int fid = ids[ix[t]];
        for (int k = 0; k < ch; k++) {
            float s = 0; for (int d = 0; d < D; d++) s += hdt[d] * M.out_v[d * ch + k];
            float sc = (k == 0) ? 3.0f : (1.5f / (1.0f + 0.25f * (float)k));
            zh[k] = s * sc + M.mcep_mean[k] + (M.has_prior ? M.alpha_prior[0] * M.prior_h[fid * ch + k] : 0.0f);
        }
        for (int k = 0; k < cn; k++) {
            float s = 0; for (int d = 0; d < D; d++) s += hdt[d] * M.out_n[d * cn + k];
            float sc = (k == 0) ? 2.5f : (1.2f / (1.0f + 0.28f * (float)k));
            zn[k] = s * sc + M.mcep_mean[ch + k] + (M.has_prior ? M.alpha_prior[1] * M.prior_n[fid * cn + k] : 0.0f);
        }
        double* sh = spec_h.d + (size_t)t * N_BINS_H;
        for (int b = 0; b < N_BINS_H; b++) {
            double acc = 0; for (int k = 0; k < ch; k++) acc += (double)zh[k] * Bh[k * N_BINS_H + b];
            sh[b] = acc;
        }
        double* sn = spec_n.d + (size_t)t * N_BINS_N;
        for (int b = 0; b < N_BINS_N; b++) {
            double acc = 0; for (int k = 0; k < cn; k++) acc += (double)zn[k] * Bn[k * N_BINS_N + b];
            sn[b] = acc;
        }
    }

    vocode_pcm(f0.d, spec_h.d, spec_n.d, T, M.glottal_phase, M.c.n_phase, dur[0], dur[L - 1], pcm);
    return true;
}

#ifdef AWA_WASM
static Model g_wasm_model;
static float* g_wasm_pcm = nullptr;

extern "C" {
__attribute__((export_name("tts_load")))
int tts_load(const uint8_t* data, int len) {
    std::memset((void*)&g_wasm_model, 0, sizeof(Model));
    bool ok = g_wasm_model.load_mem(data, len);
    if (ok) wasm_mark();
    return ok ? 1 : 0;
}

__attribute__((export_name("tts_synth")))
int tts_synth(const char* text) {
    Vec<float> pcm;
    if (!synthesize_pcm(g_wasm_model, text, pcm)) { g_wasm_pcm = nullptr; return 0; }
    g_wasm_pcm = pcm.d;
    int n = pcm.n;
    pcm.d = nullptr; pcm.n = pcm.cap = 0;
    return n;
}

__attribute__((export_name("tts_pcm_ptr")))
const float* tts_pcm_ptr() { return g_wasm_pcm; }
} // extern "C"
#else
static bool synthesize(const Model& M, const char* text, const char* wav_path) {
    Vec<float> pcm;
    if (!synthesize_pcm(M, text, pcm)) return false;
    return write_wav(wav_path, pcm.d, pcm.n);
}

// Invoke Engine 2 (separate Kanji G2P binary) when input contains Kanji / numbers / ASCII
static bool run_g2p_engine(const char* g2p_bin, const char* g2p_model, const char* text, Vec<char>& out) {
    Vec<char> cmd;
    auto push_s = [&](const char* s) { while (*s) cmd.push(*s++); };
#if defined(_WIN32)
    push_s("\""); push_s(g2p_bin); push_s("\" \""); push_s(g2p_model); push_s("\" \"");
    for (const char* p = text; *p; p++) { if (*p == '"') push_s("\\\""); else cmd.push(*p); }
    push_s("\"");
#else
    push_s("'"); push_s(g2p_bin); push_s("' '"); push_s(g2p_model); push_s("' '");
    for (const char* p = text; *p; p++) { if (*p == '\'') push_s("'\\''"); else cmd.push(*p); }
    push_s("'");
#endif
    cmd.push('\0');
    FILE* pp = AWA_POPEN(cmd.d, "r");
    if (!pp) return false;
    char buf[512];
    while (size_t n = std::fread(buf, 1, sizeof(buf), pp)) {
        for (size_t i = 0; i < n; i++) out.push(buf[i]);
    }
    int rc = AWA_PCLOSE(pp);
    while (out.n > 0 && (out[out.n - 1] == '\n' || out[out.n - 1] == '\r')) out.n--;
    out.push('\0');
    return rc == 0 && out.n > 1;
}

int main(int argc, char** argv) {
    const char* g2p_bin = nullptr;
    const char* g2p_model = nullptr;
    int a = 1;
    if (argc >= 6 && std::strcmp(argv[1], "--g2p") == 0) {
        g2p_bin = argv[2];
        g2p_model = argv[3];
        a = 4;
    }
    if (argc - a < 3) {
        std::fprintf(stderr, "Usage: %s [--g2p <g2p_bin> <g2p_model>] <model.k2fn> <text|-> <out.wav>\n", argv[0]);
        return 1;
    }
    const char* model_path = argv[a];
    const char* text_arg = argv[a + 1];
    const char* wav_path = argv[a + 2];

    Vec<char> text_buf;
    if (std::strcmp(text_arg, "-") == 0) {
        char b[512];
        while (size_t n = std::fread(b, 1, sizeof(b), stdin))
            for (size_t i = 0; i < n; i++) text_buf.push(b[i]);
        text_buf.push('\0');
    } else {
        for (const char* p = text_arg; *p; p++) text_buf.push(*p);
        text_buf.push('\0');
    }

    const char* reading = text_buf.d;
    Vec<char> g2p_out;
    if (g2p_bin && g2p_model && has_kanji_or_alnum(reading)) {
        if (!run_g2p_engine(g2p_bin, g2p_model, reading, g2p_out)) {
            std::fprintf(stderr, "G2P engine failed\n");
            return 2;
        }
        reading = g2p_out.d;
    }

    Model M;
    if (!M.load(model_path)) {
        std::fprintf(stderr, "Failed to load model: %s\n", model_path);
        return 3;
    }
    if (!synthesize(M, reading, wav_path)) {
        std::fprintf(stderr, "Synthesis failed for input\n");
        return 4;
    }
    return 0;
}
#endif
