// DMU Streaming Master - one-screen mastering for Akai MPC, by Digital Music Ukraine.
// SPDX-License-Identifier: MIT
//
// Signal path (stereo, 44.1 kHz):
//   in -> 8-band tone match (towards the chosen style's reference) + Low / Air -> loudness-neutral makeup
//      -> Track = Vocal: the centre's voice range (1-4 kHz) makes the sides step back while it sounds, "s" is softened
//         Track = Instrum.: that range is opened to the instruments (sides lifted), no de-essing
//      -> mono bass + width -> 3-band parallel compression (Density) -> soft saturation below 2.5 kHz (Warmth)
//      -> drive (set by the loudness measurement and the Platform) -> true-peak limiter -> Output trim -> out
//
// MEASURE plays the track once: it stores the source loudness, its 8-band balance, and how loud the limiter's output
// would be at 12 drive settings at once. From that curve the drive for any platform is known without another pass.
#include "mpc_plugin.h"
#include "mpc_resources.h"
#include "dsp/biquad.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>
using namespace mpc::dsp;

namespace {
constexpr int NB = 8, NC = 12, HB = 400;
constexpr float kCentre[NB] = {45, 90, 180, 360, 900, 2200, 5000, 11000};
constexpr float kKw[NB] = {-7.5f, -2.2f, -0.6f, -0.2f, 0.2f, 2.9f, 3.9f, 4.0f};      // K-weighting at the centres, dB
constexpr float kFirstDrive = -9.0f, kStepDrive = 3.0f, kSimCeil = -1.0f, kRefLufs = -18.0f;

struct Style { const char* name; float ref[NB]; float density, warmth, width, ratio, atk, rel; bool fixed = false; };
#include "styles.inc"
#include "presets.inc"
struct Target { const char* name; float lufs, ceil; };
constexpr Target kTargets[] = {{"Spotify", -14, -1}, {"Apple Music", -16, -1}, {"SoundCloud", -14, -1},
                               {"YouTube", -14, -1}, {"DMU Loud", -10, -2}, {"Club", -8.5f, -1}};

inline float db2g(float d) { return std::pow(10.0f, d * 0.05f); }
inline float pw2db(double p) { return p > 1e-12 ? (float)(10.0 * std::log10(p)) : -120.0f; }
inline float shape(float x) { x = mpc::clamp(x, -3.0f, 3.0f); const float q = x * x; return x * (27.0f + q) / (27.0f + 9.0f * q); }

BiquadCoeffs raw(double b0, double b1, double b2, double a0, double a1, double a2)
{ BiquadCoeffs c; c.b0 = (float)(b0 / a0); c.b1 = (float)(b1 / a0); c.b2 = (float)(b2 / a0); c.a1 = (float)(a1 / a0); c.a2 = (float)(a2 / a0); return c; }
BiquadCoeffs kShelf(double sr)
{ const double K = std::tan(M_PI * 1681.974450955533 / sr), Q = 0.7071752369554196, Vh = std::pow(10.0, 3.999843853973347 / 20), Vb = std::pow(Vh, 0.4996667741545416);
  return raw(Vh + Vb * K / Q + K * K, 2 * (K * K - Vh), Vh - Vb * K / Q + K * K, 1 + K / Q + K * K, 2 * (K * K - 1), 1 - K / Q + K * K); }
BiquadCoeffs kHigh(double sr)
{ const double K = std::tan(M_PI * 38.13547087602444 / sr), Q = 0.5003270373238773; const double a0 = 1 + K / Q + K * K;
  BiquadCoeffs c = raw(a0, -2 * a0, a0, a0, 2 * (K * K - 1), 1 - K / Q + K * K); return c; }

// Gated integrated loudness over a histogram of 400 ms blocks (0.2 LU bins, -70..+10).
struct Integrator
{
    std::vector<int> h; int count = 0;
    void init() { h.assign(HB, 0); clear(); }
    void clear() { std::fill(h.begin(), h.end(), 0); count = 0; }
    void add(float lufs) { const int i = (int)((lufs + 70.0f) * 5.0f); if (lufs < -70.0f) return; ++h[(size_t)std::min(i, HB - 1)]; ++count; }
    static double pw(int i) { return std::pow(10.0, (-70.0 + (i + 0.5) * 0.2) / 10.0); }
    void precompute(std::vector<double>& t) const { t.resize(HB); for (int i = 0; i < HB; ++i) t[(size_t)i] = pw(i); }
    float result(const std::vector<double>& t) const
    {
        if (!count) return -70.0f;
        double s = 0; int n = 0; for (int i = 0; i < HB; ++i) { s += t[(size_t)i] * h[(size_t)i]; n += h[(size_t)i]; }
        const float gate = pw2db(s / n) - 10.0f; s = 0; n = 0;
        for (int i = std::max(0, (int)((gate + 70.0f) * 5.0f)); i < HB; ++i) { s += t[(size_t)i] * h[(size_t)i]; n += h[(size_t)i]; }
        return n ? pw2db(s / n) : -70.0f;
    }
};
// 400 ms (4 x 100 ms) and 3 s (30 x 100 ms) sliding power.
struct Slider
{
    double q[30] = {}; int pos = 0, filled = 0;
    void clear() { std::memset(q, 0, sizeof q); pos = filled = 0; }
    void push(double p) { q[pos] = p; pos = (pos + 1) % 30; if (filled < 30) ++filled; }
    float mean(int n) const { double s = 0; for (int i = 1; i <= n; ++i) s += q[(pos - i + 30) % 30]; return -0.691f + pw2db(s / n); }
};
struct KWeight
{
    StereoBiquad a, b;
    void prepare(double sr) { a.setCoeffs(kShelf(sr)); b.setCoeffs(kHigh(sr)); reset(); }
    void reset() { a.reset(); b.reset(); }
    float power(float l, float r) { a.process(l, r); b.process(l, r); return l * l + r * r; }
};
// 4x oversampled peak (12 taps per phase, windowed sinc), stereo.
struct TruePeak
{
    static constexpr int T = 12;
    float c[3][T]; float xl[T * 2] = {}, xr[T * 2] = {}; int p = 0;
    void prepare()
    {
        for (int k = 0; k < 3; ++k)
        {
            double s = 0; const double fr = (k + 1) * 0.25;
            for (int i = 0; i < T; ++i)
            { const double t = i - (T / 2 - 1) - fr, x = M_PI * t, w = 0.5 + 0.5 * std::cos(M_PI * t / (T / 2 + 0.5));
              c[k][i] = (float)(std::fabs(t) < 1e-9 ? 1.0 : std::sin(x) / x * w); s += c[k][i]; }
            for (int i = 0; i < T; ++i) c[k][i] = (float)(c[k][i] / s);
        }
        reset();
    }
    void reset() { std::memset(xl, 0, sizeof xl); std::memset(xr, 0, sizeof xr); p = 0; }
    float process(float l, float r)   // peak around the sample 6 frames ago
    {
        xl[p] = xl[p + T] = l; xr[p] = xr[p + T] = r; p = p + 1 == T ? 0 : p + 1;
        const float *a = xl + p, *b = xr + p; float m = std::max(std::fabs(a[5]), std::fabs(b[5]));
        for (int k = 0; k < 3; ++k)
        { float u = 0, v = 0; for (int i = 0; i < T; ++i) { u += c[k][i] * a[i]; v += c[k][i] * b[i]; }
          m = std::max(m, std::max(std::fabs(u), std::fabs(v))); }
        return m;
    }
};
} // namespace

class DmuMaster : public mpc::Plugin
{
public:
    enum { kOut, kStyle, kPlatform, kAmount, kLow, kDensity, kWarmth, kAir, kWidth, kLoud, kMeasure, kCompare, kMatch,
           kStatus, kInt, kShort, kTP, kGR, kSource, kReset, kGoal, kTrack, kVocal,
           kSlot, kSave, kLoad, kAuto, kPos, kChar, kName, kMsg, kQuick, kList, kOpen = kList + PresetBank::N, kBarLufs, kBarPeak, kBarShort, kBarLimit, kOpen2, kNum };   // kOpen / kOpen2: the Platform / Style pick-list is on the screen
    // What a user preset holds. Append only.
    static constexpr int NV = 12, kPre[NV] = {kPlatform, kStyle, kTrack, kAmount, kLow, kDensity, kWarmth, kAir, kWidth, kLoud, kVocal, kMatch};
    enum { mNone, mSaved, mNoFile, mReplace, mEmpty, mLoaded, mFull, mReset };
    // Knobs every Platform + Style pair remembers for itself.
    static constexpr int NK = 7, NP = 6, kMem[NK] = {kAmount, kLow, kDensity, kWarmth, kAir, kWidth, kLoud};
    // Factory knob positions of a Platform + Style pair (order of kMem). The knobs show the real values the sound uses.
    static constexpr int NK2 = NP * kNumStyles, NKEY = NK2 * 2;   // key = Track * NK2 + Platform * styles + Style
    static float factory(int key, int k)
    {
        const bool inst = key >= NK2; const Style& s = kStyles[key % kNumStyles]; const bool loud = (key % NK2) / kNumStyles >= 4;   // DMU Loud, Club: denser, so the limiter works less
        if (s.density <= 0.0f && k == 2) return 0.0f; if (s.density <= 0.0f && k == 5) return 100.0f;   // Clean
        switch (k) { case 0: return 60.0f; case 2: return std::round(s.density * 100.0f) + (loud ? 10.0f : 0.0f) + (inst ? 5.0f : 0.0f); case 3: return std::round(s.warmth * (inst ? 100.0f : 85.0f));
                     case 5: return std::round(100.0f + (s.width - 1.0f) * 60.0f) + (inst ? 8.0f : 0.0f); default: return 0.0f; }
    }
    enum { sNone, sWait, sRun, sReady, sLoaded };   // Loaded: the measurement came with the project or preset
    static constexpr int LA = 64, DL = LA + 8, RB = 256;   // look-ahead, total delay, ring size

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i; i.name = "DMU Streaming Master"; i.vendor = "Digital Music Ukraine";
        i.uniqueId = MPC_FOURCC('D', 'm', 'u', 'M'); i.version = 110; i.isInstrument = false;
        i.numInputs = 2; i.numOutputs = 2; i.latencySamples = DL; i.tailSamples = DL; return i;
    }
    DmuMaster() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        std::vector<std::string> st, pl; for (auto& s : kStyles) st.push_back(s.name); for (auto& t : kTargets) { char b[40]; std::snprintf(b, sizeof b, "%s %g LUFS", t.name, t.lufs); pl.push_back(b); }
        addParam(floatParam("out", "Output", -12, 0, 0, "", 1));
        addParam(choiceParam("style", "Style", st, 0));
        addParam(choiceParam("platform", "Platform", pl, 0));
        addParam(floatParam("amount", "Amount", 0, 100, 60, "", 0));
        addParam(floatParam("low", "Low", -6, 6, 0, "", 1));
        addParam(floatParam("density", "Density", 0, 100, factory(0, 2), "", 0));
        addParam(floatParam("warmth", "Warmth", 0, 100, factory(0, 3), "", 0));
        addParam(floatParam("air", "Air", -6, 6, 0, "", 1));
        addParam(floatParam("width", "Width", 0, 200, factory(0, 5), "", 0));
        addParam(floatParam("loud", "Loudness", -6, 6, 0, "", 1));
        addParam(boolParam("measure", "Measure", false));
        addParam(choiceParam("ab", "Compare", {"Master", "Original"}, 0));
        addParam(boolParam("match", "Tone Match", true));
        auto ro = [this](Param p) { p.automatable = false; addParam(p); };
        ro(choiceParam("status", "Status", {"Not measured", "Press PLAY", "Measuring", "Ready", "Loaded"}, 0));
        ro(floatParam("mint", "LUFS Total", -40, 0, -40, "", 1));
        ro(floatParam("mshort", "LUFS Short", -40, 0, -40, "", 1));
        ro(floatParam("mtp", "True Peak", -40, 3, -40, "", 1));
        ro(floatParam("mgr", "Limiting", 0, 20, 0, "", 1));
        ro(floatParam("msrc", "Source LUFS", -40, 0, -40, "", 1));
        addParam(boolParam("reset", "Reset", false));
        ro(floatParam("goal", "Target", -24, 0, -14, "", 1));
        addParam(choiceParam("track", "Track", {"Vocal", "Instrum."}, 0));
        addParam(floatParam("vocal", "Vocal", -6, 6, 0, "", 1));
        std::vector<std::string> sl, po, ch; for (int i = 1; i <= PresetBank::N; ++i) sl.push_back(std::to_string(i)); for (int i = 1; i <= PresetBank::LEN; ++i) po.push_back(std::to_string(i));
        for (const char* c = kChars; *c; ++c) ch.push_back(*c == ' ' ? std::string("space") : std::string(1, *c));
        addParam(choiceParam("slot", "Slot", sl, 0)); addParam(boolParam("psave", "Save", false)); addParam(boolParam("pload", "Load", false)); addParam(boolParam("pauto", "Auto Name", false));
        addParam(choiceParam("npos", "Position", po, 0)); addParam(choiceParam("nchar", "Letter", ch, 0));
        ro(floatParam("pname", "Name", 0, 1, 0, "", 2)); ro(floatParam("pmsg", "Message", 0, 1, 0, "", 2)); addParam(boolParam("pquick", "Save Preset", false));
        for (int i = 0; i < PresetBank::N; ++i) { Param q = floatParam("pl", "Preset", 0, 1, 0, "", 2); q.id += std::to_string(i + 1); q.name += " " + std::to_string(i + 1); ro(q); }
        addParam(boolParam("openp", "Platform List", false));
        ro(floatParam("blufs", "Bar LUFS", 0, 1, 0, "", 2)); ro(floatParam("bpeak", "Bar Peak", 0, 1, 0, "", 2)); ro(floatParam("bshort", "Bar Short", 0, 1, 0, "", 2)); ro(floatParam("blimit", "Bar Limiting", 0, 1, 0, "", 2)); addParam(boolParam("opens", "Style List", false));
        for (auto& a : st_) a.store(0.0f);
        for (int q = 0; q < NKEY; ++q) for (int k = 0; k < NK; ++k) mem_[q][k].store(factory(q, k));
        autoName(); showName();
    }
    bool formatValue(int i, float v, std::string& o) override
    {
        char b[48];
        if (i == kName) { std::lock_guard<std::mutex> g(bank_.m); o = shown_; return true; }
        if (i == kMsg)
        {
            const int c = msg_.load(), n = msgSlot_.load() + 1; static const char* const t[] = {"", "Saved to slot %d", "Cannot write to this drive", "Slot %d taken: SAVE again", "Slot %d is empty", "Loaded slot %d", "All 4 slots are full", "All knobs are reset"};
            if (c == mNone || c == mNoFile || c == mFull || c == mReset) o = t[c]; else { std::snprintf(b, sizeof b, t[c], n); o = b; } return true;
        }
        if (i >= kList && i < kOpen) { std::lock_guard<std::mutex> g(bank_.m); const Slot& q = bank_.s[i - kList]; o = std::to_string(i - kList + 1) + "   " + (q.used ? q.name : "empty"); return true; }
        if (i == kInt || i == kShort || i == kTP || i == kSource) { if (v <= -39.5f) { o = "--"; return true; } std::snprintf(b, sizeof b, "%.1f", v); o = b; return true; }
        if (i == kAmount || i == kDensity || i == kWarmth || i == kWidth) { std::snprintf(b, sizeof b, "%d%%", (int)std::lround(v)); o = b; return true; }
        if (i == kOut || i == kLow || i == kAir || i == kLoud || i == kGR || i == kVocal) { std::snprintf(b, sizeof b, "%.1f dB", std::fabs(v) < 0.05f ? 0.0f : v); o = b; return true; }
        if (i == kGoal)   // what the file will be, and what a normalising platform plays it at
        {
            const Target& t = kTargets[mpc::clamp(getInt(kPlatform), 0, NP - 1)];
            if (getInt(kPlatform) < 4 && v > t.lufs + 0.05f) std::snprintf(b, sizeof b, "%.1f, plays %.0f", v, t.lufs); else std::snprintf(b, sizeof b, "%.1f LUFS", v);
            o = b; return true;
        }
        return false;
    }
    // Extra state: valid flag, source loudness, 8 band levels, 12-point loudness curve.
    static constexpr int NS = 2 + NB + NC;
    void saveExtraState(std::vector<uint8_t>& o) override
    {
        auto w = [&o](float f) { uint8_t b[4]; std::memcpy(b, &f, 4); o.insert(o.end(), b, b + 4); };
        o.push_back(3); o.push_back((uint8_t)NP); o.push_back((uint8_t)kNumStyles); o.push_back((uint8_t)NK); for (auto& a : st_) w(a.load()); for (auto& q : mem_) for (auto& a : q) w(a.load());
        std::lock_guard<std::mutex> g(bank_.m); o.push_back(edited_); o.insert(o.end(), name_, name_ + PresetBank::LEN);   // the name being edited
    }
    void loadExtraState(const uint8_t* d, size_t n) override
    {
        key_ = -1; resync_ = true;                                      // take the loaded knobs as they are
        if (n < 4 + 4 * (size_t)NS || d[0] != 3 || d[3] != NK) return;
        const int np = d[1], ns = d[2]; const uint8_t* q = d + 4; auto rd = [&q](int i) { float f; std::memcpy(&f, q + 4 * i, 4); return f; };
        if (const size_t at = 4 + 4 * ((size_t)NS + (size_t)np * ns * 2 * NK); n >= at + 1 + PresetBank::LEN)
        { std::lock_guard<std::mutex> g(bank_.m); heldEdit_ = d[at] == 1; for (int i = 0; i < PresetBank::LEN; ++i) { const char c = (char)d[at + 1 + i]; held_[i] = c && std::strchr(kChars, c) ? c : ' '; } held_[PresetBank::LEN] = 1; }
        // A preset must not replace the measurement of the song that is already loaded.
        if (st_[0].load() < 0.5f)
        {
            float t[NS]; bool ok = true; for (int i = 0; i < NS; ++i) { t[i] = rd(i); ok = ok && std::isfinite(t[i]) && std::fabs(t[i]) <= 200.0f; }
            if (ok) { for (int i = 0; i < NS; ++i) st_[i].store(t[i]); loaded_ = t[0] > 0.5f; }
        }
        if (n < 4 + 4 * ((size_t)NS + (size_t)np * ns * 2 * NK)) return;
        for (int t = 0; t < 2; ++t) for (int a = 0; a < std::min(np, NP); ++a) for (int b = 0; b < std::min(ns, kNumStyles); ++b) for (int k = 0; k < NK; ++k)
        { const float f = rd(NS + ((t * np + a) * ns + b) * NK + k); const mpc::Param& p = param(kMem[k]); if (std::isfinite(f)) mem_[t * NK2 + a * kNumStyles + b][k].store(mpc::clamp(f, p.min, p.max)); }
    }

    void prepare(double sr, int) override
    {
        sr_ = sr; hop_ = (int)std::lround(sr * 0.1);
        kwIn_.prepare(sr); kwOut_.prepare(sr); kwSim_.prepare(sr); tpDet_.prepare(); tpOut_.prepare();
        iIn_.init(); iOut_.init(); for (auto& h : iSim_) h.init(); iIn_.precompute(tab_);
        for (int b = 0; b < NB; ++b) ana_[b].setCoeffs(BiquadCoeffs::bandpass(sr, kCentre[b], 1.2f));
        // Interaction of the 8 EQ filters (dB at each centre per dB of each filter), inverted once here.
        double m[NB][NB * 2] = {};
        for (int j = 0; j < NB; ++j) { const BiquadCoeffs c = eqCoeffs(j, 3.0f); for (int i = 0; i < NB; ++i) m[i][j] = mag(c, kCentre[i]) / 3.0; m[j][NB + j] = 1; }
        for (int i = 0; i < NB; ++i)
        { const double d = m[i][i]; for (double& v : m[i]) v /= d;
          for (int k = 0; k < NB; ++k) if (k != i) { const double f = m[k][i]; for (int j = 0; j < NB * 2; ++j) m[k][j] -= f * m[i][j]; } }
        for (int i = 0; i < NB; ++i) for (int j = 0; j < NB; ++j) inv_[i][j] = (float)m[i][NB + j];
        const float x1 = 140.0f, x2 = 2500.0f;
        for (int k = 0; k < 2; ++k) { lp1_[k].setCoeffs(BiquadCoeffs::lowpass(sr, x1)); hp1_[k].setCoeffs(BiquadCoeffs::highpass(sr, x1));
                                      lp2_[k].setCoeffs(BiquadCoeffs::lowpass(sr, x2)); hp2_[k].setCoeffs(BiquadCoeffs::highpass(sr, x2)); }
        ap_.setCoeffs(BiquadCoeffs::allpass(sr, x2)); sideHp_.setCoeffs(BiquadCoeffs::highpass(sr, 110.0f));
        bpVm_.setCoeffs(BiquadCoeffs::bandpass(sr, 2000.0f, 0.65f)); bpVs_.setCoeffs(BiquadCoeffs::bandpass(sr, 2000.0f, 0.65f)); bpSm_.setCoeffs(BiquadCoeffs::bandpass(sr, 6800.0f, 1.0f));
        { auto k = [sr](float ms) { return 1.0f - std::exp(-1000.0f / (ms * (float)sr)); }; cVa_ = k(15); cVr_ = k(180); cSa_ = k(1.5f); cSr_ = k(45); }
        relF_ = 1.0f - std::exp(-1.0f / (0.080f * (float)sr)); relS_ = 1.0f - std::exp(-1.0f / (0.600f * (float)sr)); atkS_ = 1.0f - std::exp(-1.0f / (0.030f * (float)sr));
        for (int k = 0; k < NC; ++k) simDrive_[k] = db2g(kFirstDrive + kStepDrive * (float)k);
        const std::string& pf = mpc::pluginFolder(); const size_t cut = pf.rfind('/');
        bank_.start(NV, !testFile_.empty() ? testFile_ : pf.find(" - VST - ") != std::string::npos && cut != std::string::npos ? pf.substr(0, cut) + "/.DMU Streaming Master presets.bin" : std::string());
        reset();
    }
    void reset() override
    {
        kwIn_.reset(); kwOut_.reset(); kwSim_.reset(); tpDet_.reset(); tpOut_.reset(); for (auto& e : eq_) e.reset();
        for (int k = 0; k < 2; ++k) { lp1_[k].reset(); hp1_[k].reset(); lp2_[k].reset(); hp2_[k].reset(); }
        ap_.reset(); sideHp_.reset(); vocM_.reset(); vocS_.reset(); bpVm_.reset(); bpSm_.reset(); bpVs_.reset(); eV_ = eS_ = eW_ = kS_ = kSt_ = kD_ = kDt_ = 0;
        std::memset(rl_, 0, sizeof rl_); std::memset(rr_, 0, sizeof rr_); std::memset(dl_, 0, sizeof dl_); std::memset(dr_, 0, sizeof dr_);
        for (float& v : box_) v = 1.0f; boxSum_ = (float)LA; dqH_ = dqT_ = 0; w_ = 0; fast_ = slow_ = 1.0f;
        for (int b = 0; b < 3; ++b) { env_[b] = 0; cg_[b] = cgT_[b] = 1.0f; avg_[b] = -2.0f; } ctl_ = 0;
        clearMeters(); playing_ = false; measuring_ = false; snap_ = true;
        for (float& e : simE_) e = 1.0f;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames; const float *il = ctx.inputs[0], *ir = ctx.inputs[1]; float *ol = ctx.outputs[0], *orr = ctx.outputs[1];
        presets(n); transport(ctx); updateTargets();
        const bool valid = st_[0].load() > 0.5f, meas = measuring_;
        const float lin = meas ? runIn_ : (valid ? st_[1].load() : -16.0f);
        const float sc = db2g(mpc::clamp(kRefLufs - lin, -24.0f, 30.0f));           // level the density / warmth stage sees
        const float drvT = db2g(driveDb_), wT = width_, trimT = db2g(get(kOut)), ceilG = db2g(ceil_ - 0.05f);
        const int cmp = meas ? 0 : getInt(kCompare); float dryT = 0.0f, wetT = trimT;
        // Original: the untouched song at the master's loudness, so the ear judges the sound and not the level.
        if (cmp == 1) { dryT = (valid ? db2g(mpc::clamp(outLufs_ - lin, -30.0f, 24.0f)) : 1.0f) * trimT; wetT = 0; }
        const float dryC = ceilG * trimT * 0.96f; const bool dryOn = dryT > 0 || dry_ > 0; if (!dryOn && dryRun_) { dryRun_ = false; dHold_ = 1; dHoldN_ = 0; dSum_ = LA; for (float& v : dBox_) v = 1; }
        if (snap_) { drv_ = drvT; wid_ = wT; dry_ = dryT; wet_ = wetT; mk_ = makeup_; snap_ = false; }
        const float inv = 1.0f / (float)n, dD = (drvT - drv_) * inv, dW = (wT - wid_) * inv, dY = (dryT - dry_) * inv, dE = (wetT - wet_) * inv, dM = (makeup_ - mk_) * inv;
        const float sat = 1.0f + 2.2f * warm_, satIn = sc * sat, satOut = 1.0f / satIn, satMix = std::min(1.0f, warm_ * 1.4f);

        for (int i = 0; i < n; ++i)
        {
            float l = il[i], r = ir[i]; if (!(std::fabs(l) < 32.0f)) l = 0; if (!(std::fabs(r) < 32.0f)) r = 0;
            const int wd = w_ & (RB - 1); dl_[wd] = l; dr_[wd] = r;
            if (meas) { accIn_ += kwIn_.power(l, r); for (int b = 0; b < NB; ++b) { float x = l, y = r; ana_[b].process(x, y); band_[b] += x * x + y * y; } }
            drv_ += dD; wid_ += dW; dry_ += dY; wet_ += dE; mk_ += dM;
            for (int b = 0; b < NB; ++b) if (eqOn_[b]) eq_[b].process(l, r);
            float m = (l + r) * 0.5f * mk_, s = (l - r) * 0.5f * mk_; if (vocOn_) { m = vocM_.process(m); s = vocS_.process(s); }
            { const float vm = bpVm_.process(m), sm = bpSm_.process(m), vs = bpVs_.process(s);
              eV_ += (vm * vm > eV_ ? cVa_ : cVr_) * (vm * vm - eV_); eS_ += (sm * sm > eS_ ? cSa_ : cSr_) * (sm * sm - eS_); eW_ += cVr_ * (vs * vs - eW_);
              kS_ += 0.02f * (kSt_ - kS_); kD_ += 0.05f * (kDt_ - kD_); s += vs * kS_; m += sm * kD_; } s = sideHp_.process(s) * wid_; l = m + s; r = m - s;
            // 3 bands, Linkwitz-Riley
            float ll = l, lr = r, hl = l, hr = r; lp1_[0].process(ll, lr); lp1_[1].process(ll, lr); hp1_[0].process(hl, hr); hp1_[1].process(hl, hr);
            float ml = hl, mr = hr; lp2_[0].process(ml, mr); lp2_[1].process(ml, mr); hp2_[0].process(hl, hr); hp2_[1].process(hl, hr); ap_.process(ll, lr);
            const float e[3] = {ll * ll + lr * lr, ml * ml + mr * mr, hl * hl + hr * hr};
            for (int b = 0; b < 3; ++b) { env_[b] += (e[b] > env_[b] ? ca_[b] : cr_[b]) * (e[b] - env_[b]); cg_[b] += 0.06f * (cgT_[b] - cg_[b]); }
            if (++ctl_ >= 16) { ctl_ = 0; control(sc); }
            ll *= cg_[0]; lr *= cg_[0]; ml *= cg_[1]; mr *= cg_[1];
            float a = ll + ml, c = lr + mr;
            if (satMix > 0.001f) { a += satMix * (shape(a * satIn) * satOut - a); c += satMix * (shape(c * satIn) * satOut - c); }
            l = a + hl * cg_[2]; r = c + hr * cg_[2];
            const float pk = tpDet_.process(l, r);
            if (meas) simulate(l, r, pk);
            // limiter: window minimum, two releases, moving average
            const float need = pk * drv_, g0 = need > ceilG ? ceilG / need : 1.0f;
            while (dqH_ != dqT_ && dqV_[(dqT_ - 1) & (RB - 1)] >= g0) --dqT_;
            dqV_[dqT_ & (RB - 1)] = g0; dqI_[dqT_ & (RB - 1)] = w_; ++dqT_;
            while (w_ - dqI_[dqH_ & (RB - 1)] >= (unsigned)(LA + 2)) ++dqH_;
            const float gm = dqV_[dqH_ & (RB - 1)];
            fast_ = gm < fast_ ? gm : fast_ + relF_ * (gm - fast_); slow_ += (gm < slow_ ? atkS_ : relS_) * (gm - slow_);
            const float g = std::min(fast_, slow_); const int bx = (int)(w_ % LA); boxSum_ += g - box_[bx]; box_[bx] = g;
            if (bx == 0) { float t = 0; for (float v : box_) t += v; boxSum_ = t; }
            const float G = boxSum_ * (1.0f / LA); minG_ = std::min(minG_, G); barG_ = std::min(barG_, G);
            rl_[wd] = l * drv_; rr_[wd] = r * drv_; const int rd = (int)((w_ - DL) & (RB - 1)); ++w_;
            float D = dry_;
            if (dryOn)   // raising the original may need its own limiter: same look-ahead, nothing else in the path
            {
                dryRun_ = true; const float a = std::max(std::fabs(dl_[wd]), std::fabs(dr_[wd])) * dry_, q = valid && a > dryC ? dryC / a : 1.0f;
                if (q <= dHold_) { dHold_ = q; dHoldN_ = DL; } else if (dHoldN_ > 0) --dHoldN_; else dHold_ = std::min(q, dHold_ + relF_ * (1.0f - dHold_));
                dSum_ += dHold_ - dBox_[bx]; dBox_[bx] = dHold_; if (bx == 0) { float t = 0; for (float v : dBox_) t += v; dSum_ = t; }
                D *= dSum_ * (1.0f / LA);
            }
            const float dc = valid ? dryC : 32.0f;
            float x = mpc::clamp(rl_[rd] * G, -ceilG, ceilG) * wet_ + mpc::clamp(dl_[rd] * D, -dc, dc), y = mpc::clamp(rr_[rd] * G, -ceilG, ceilG) * wet_ + mpc::clamp(dr_[rd] * D, -dc, dc);
            ol[i] = x; orr[i] = y;
            accOut_ += kwOut_.power(x, y); { const float tp = tpOut_.process(x, y); maxTp_ = std::max(maxTp_, tp); barP_ = std::max(barP_, tp); }
            if (++barN_ >= hop_ / 2) { barN_ = 0; bars(); }
            if (++cnt_ >= hop_) { cnt_ = 0; tick(); }
        }
    }

private:
    static BiquadCoeffs eqAt(double sr, int b, float dB)
    { if (b == 0) return BiquadCoeffs::lowShelf(sr, 62.0f, 0.7f, dB); if (b == NB - 1) return BiquadCoeffs::highShelf(sr, 7800.0f, 0.7f, dB);
      return BiquadCoeffs::peak(sr, kCentre[b], 0.9f, dB); }
    BiquadCoeffs eqCoeffs(int b, float dB) const { return eqAt(sr_, b, dB); }
    double mag(const BiquadCoeffs& c, double f) const
    { const double w = 2 * M_PI * f / sr_, c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
      const double nr = c.b0 + c.b1 * c1 + c.b2 * c2, ni = c.b1 * s1 + c.b2 * s2, dr = 1 + c.a1 * c1 + c.a2 * c2, di = c.a1 * s1 + c.a2 * s2;
      return 10 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di)); }
    void put(int i, float v) { v = mpc::clamp(v, param(i).min, param(i).max); if (std::fabs(get(i) - v) > 0.04f) { set(i, v); notifyHostParameterChanged(i); } }
    void clearMeters() { acc0(); sOut_.clear(); iOut_.clear(); maxTp_ = 0; minG_ = 1; }
    void acc0() { accIn_ = accOut_ = 0; cnt_ = 0; for (double& a : accSim_) a = 0; }

    void transport(const mpc::ProcessContext& ctx)
    {
        const bool play = !ctx.transport.valid || ctx.transport.playing, want = getBool(kMeasure);
        if (play && !playing_) clearMeters();
        if (want && !measuring_ && play && !done_)
        { measuring_ = true; acc0(); kwIn_.reset(); kwSim_.reset(); for (auto& a : ana_) a.reset(); sIn_.clear(); iIn_.clear();
          for (int k = 0; k < NC; ++k) { sSim_[k].clear(); iSim_[k].clear(); simE_[k] = simS_[k] = 1; }
          for (double& b : band_) b = 0; runIn_ = st_[0].load() > 0.5f ? st_[1].load() : -16.0f; put(kStatus, sRun); }
        if (measuring_ && (!want || !play)) { finish(); if (want) { set(kMeasure, 0); notifyHostParameterChanged(kMeasure); } }
        if (!want) done_ = false;
        if (!measuring_) put(kStatus, want ? (float)sWait : st_[0].load() > 0.5f ? (float)(loaded_ ? sLoaded : sReady) : (float)sNone);
        playing_ = play;
    }
    void simulate(float l, float r, float pk)
    {
        const float p = kwSim_.power(l, r), c = std::pow(10.0f, kSimCeil * 0.05f) * 0.994f;
        for (int k = 0; k < NC; ++k)
        {
            const float x = pk * simDrive_[k], g = c / std::max(x, c);
            simE_[k] = std::min(g, simE_[k] + relF_ * (g - simE_[k])); simS_[k] += (g < simS_[k] ? atkS_ : relS_) * (g - simS_[k]);
            const float q = std::min(simE_[k], simS_[k]) * simDrive_[k]; simP_[k] += p * q * q;
        }
        if (++simN_ >= 64) { simN_ = 0; for (int k = 0; k < NC; ++k) { accSim_[k] += simP_[k]; simP_[k] = 0; } }
    }
    void finish()
    {
        measuring_ = false; done_ = getBool(kMeasure);
        if (iIn_.count < 60) return;                                     // under ~6 s of music: keep the old result
        float bal[NB], mean = 0; for (int b = 0; b < NB; ++b) { bal[b] = pw2db(band_[b]); mean += bal[b] / NB; }
        st_[1].store(iIn_.result(tab_)); for (int b = 0; b < NB; ++b) st_[2 + b].store(bal[b] - mean);
        for (int k = 0; k < NC; ++k) st_[2 + NB + k].store(iSim_[k].result(tab_));
        st_[0].store(1.0f); loaded_ = false; put(kSource, st_[1].load());
    }
    // LED bars, 20 times a second: 31 lights each. The LUFS bars are relative to the platform's target, the peak bar to its ceiling.
    void led(int p, float v)
    {
        const int n = mpc::clamp((int)std::lround(v * 31.0f), 0, 31); int& last = barL_[p - kBarLufs]; if (n == last) return;
        last = n; tell(p, n == 31 ? 1.0f : n ? ((float)n + 0.2f) / 31.0f : 0.0f);
    }
    void bars()
    {
        const Target& t = kTargets[mpc::clamp(getInt(kPlatform), 0, NP - 1)]; const float goal = t.lufs + get(kLoud);
        const float mo = sOut_.filled ? sOut_.mean(std::min(4, sOut_.filled)) : -99.0f, sh = sOut_.filled ? sOut_.mean(sOut_.filled) : -99.0f;
        const float pk = barP_ > 1e-5f ? 20.0f * std::log10(barP_) : -99.0f, gr = -20.0f * std::log10(std::max(barG_, 0.05f)); barP_ = 0; barG_ = 1;
        pkNow_ = std::max(pk, pkNow_ - 1.2f); grNow_ = std::max(gr, grNow_ - 0.4f);
        led(kBarLufs, (mo - goal + 24.0f) / 30.0f); led(kBarShort, (sh - goal + 24.0f) / 30.0f);
        led(kBarPeak, (pkNow_ - t.ceil + 30.0f) / 32.0f); led(kBarLimit, grNow_ / 12.0f);
    }
    void tick()   // every 100 ms
    {
        const double inv = 1.0 / hop_;
        sOut_.push(accOut_ * inv); if (sOut_.filled >= 4) iOut_.add(sOut_.mean(4));
        if (measuring_)
        {
            sIn_.push(accIn_ * inv); if (sIn_.filled >= 4) iIn_.add(sIn_.mean(4));
            for (int k = 0; k < NC; ++k) { sSim_[k].push(accSim_[k] * inv); if (sSim_[k].filled >= 4) iSim_[k].add(sSim_[k].mean(4)); }
            if (iIn_.count > 20) runIn_ += 0.1f * (iIn_.result(tab_) - runIn_);
        }
        acc0();
        if (++pub_ >= 2)
        {
            pub_ = 0; put(kInt, iOut_.count ? iOut_.result(tab_) : -40.0f); put(kShort, sOut_.filled >= 4 ? sOut_.mean(sOut_.filled) : -40.0f);
            put(kTP, maxTp_ > 1e-4f ? 20.0f * std::log10(maxTp_) : -40.0f); put(kGR, -20.0f * std::log10(std::max(minG_, 0.05f))); minG_ = 1.0f;
            put(kSource, st_[0].load() > 0.5f ? st_[1].load() : -40.0f);
        }
    }
    void control(float sc)   // every 16 samples: band compressor gains
    {
        static constexpr float thr[3] = {-26.0f, -28.0f, -37.0f};        // at the -18 LUFS working level
        const float sdb = 20.0f * std::log10(sc);
        if (inst_) { kSt_ = 0.15f * am_; kDt_ = 0.0f; }                 // sides +1.2 dB at full Amount
        else
        {
            const float v = 10.0f * std::log10(eV_ + 1e-9f), w = 10.0f * std::log10(eW_ + 1e-9f), e = 10.0f * std::log10(eS_ + 1e-9f);
            const float here = mpc::clamp((v + sdb + 42.0f) / 10.0f, 0.0f, 1.0f) * mpc::clamp((v - w + 2.0f) / 6.0f, 0.0f, 1.0f);   // a voice-range signal in the centre
            kSt_ = std::pow(10.0f, -0.05f * here * am_ * (2.5f + 0.35f * std::max(0.0f, vocCur_))) - 1.0f;
            const float over = mpc::clamp((e - v + 1.0f) * 0.7f, 0.0f, 6.0f);                                        // sibilance louder than the voice itself
            kDt_ = std::pow(10.0f, -0.05f * over * (0.4f + am_)) - 1.0f;
            if (over > 0.5f) ++dbgS_; ++dbgN_;
        }
        for (int b = 0; b < 3; ++b)
        {
            const float lv = 10.0f * std::log10(env_[b] * 0.5f + 1e-9f) + sdb, over = lv - thr[b];
            const float o = over <= -4.0f ? 0.0f : over < 4.0f ? (over + 4.0f) * (over + 4.0f) * 0.0625f : over;
            const float red = -o * slope_; if (lv > -55.0f) avg_[b] += avgC_ * (red - avg_[b]);
            const float wet = db2g(mpc::clamp(red - avg_[b], -18.0f, 9.0f)); cgT_[b] = 1.0f + (b == 1 ? densMid_ : dens_) * (wet - 1.0f);
        }
    }
    // Platform or Style changed: bring back that pair's own knobs. Otherwise keep the pair's memory up to date.
    void recall()
    {
        const int key = mpc::clamp(getInt(kPlatform), 0, NP - 1) * kNumStyles + mpc::clamp(getInt(kStyle), 0, kNumStyles - 1) + (getInt(kTrack) == 1 ? NK2 : 0);
        const bool rst = pressed(0, kReset);
        if (rst) { tell(kOut, param(kOut).def); tell(kVocal, param(kVocal).def); tell(kMatch, param(kMatch).def); say(mReset, 0); for (int k = 0; k < NK; ++k) mem_[key][k].store(factory(key, k)); }
        if (rst || (key_ >= 0 && key != key_))
        { for (int k = 0; k < NK; ++k) { const float v = mem_[key][k].load(); if (std::fabs(get(kMem[k]) - v) > 1e-4f) { set(kMem[k], v); notifyHostParameterChanged(kMem[k]); } } }
        else for (int k = 0; k < NK; ++k) mem_[key][k].store(get(kMem[k]));
        key_ = key;
    }
    // Push buttons act on every tap, whichever way the switch behind them flips.
    bool pressed(int b, int p) { const bool v = getBool(p); const bool hit = v != btn_[b]; btn_[b] = v; return hit; }
    void bump(int p) { set(p, get(p) > 0.5f ? 0.0f : 1.0f); notifyHostParameterChanged(p); }
    void redraw(int p) { const float v = get(p); tell(p, v > 0.5f ? 0.0f : 1.0f); tell(p, v); }   // the text is read again, the value stays
    void tell(int p, float v) { set(p, v); notifyHostParameterChanged(p); }
    void say(int m, int slot) { msgT_ = (int)(sr_ * 5.0); msg_ = m; msgSlot_ = slot; bump(kMsg); }
    static int charIndex(char c) { const char* q = c ? std::strchr(kChars, c) : nullptr; return q ? (int)(q - kChars) : 0; }
    void showName()   // the cursor is shown in brackets; the caller holds the lock
    {
        int n = PresetBank::LEN; while (n > 0 && name_[n - 1] == ' ') --n; n = std::max(n, pos_ + 1); int o = 0;
        for (int i = 0; i < n; ++i) { if (i == pos_) shown_[o++] = '['; shown_[o++] = i == pos_ && name_[i] == ' ' ? '_' : name_[i]; if (i == pos_) shown_[o++] = ']'; }
        shown_[o] = 0;
    }
    void autoName()   // "Dark Trap Spotify", with a number if that is taken; the caller holds the lock
    {
        const char* st = kStyles[mpc::clamp(getInt(kStyle), 0, kNumStyles - 1)].name; const char* pl = kTargets[mpc::clamp(getInt(kPlatform), 0, NP - 1)].name;
        for (int k = 1; k <= PresetBank::N + 1; ++k)
        {
            char b[64], tail[16] = ""; if (k > 1) std::snprintf(tail, sizeof tail, " %d", k);
            const int room = PresetBank::LEN - (int)std::strlen(tail);
            std::snprintf(b, sizeof b, "%s %s", st, pl); b[room] = 0; std::strcat(b, tail);
            bool taken = false; for (auto& q : bank_.s) taken = taken || (q.used && std::strcmp(q.name, b) == 0);
            if (!taken) { const int n = (int)std::strlen(b); for (int i = 0; i < PresetBank::LEN; ++i) name_[i] = i < n ? b[i] : ' '; break; }
        }
    }
    void presets(int n)   // once per block, before the knobs are read
    {
        std::unique_lock<std::mutex> g(bank_.m, std::try_to_lock); if (!g.owns_lock()) return;          // busy: the next block does it
        const int slot = mpc::clamp(getInt(kSlot), 0, PresetBank::N - 1); bool nameNew = false, posNew = false, again = false; int m = -1, sel = -1;
        if (resync_) { resync_ = false; btn_[0] = getBool(kReset); btn_[1] = getBool(kSave); btn_[2] = getBool(kLoad); btn_[3] = getBool(kAuto); btn_[4] = getBool(kQuick); pos_ = getInt(kPos); chr_ = getInt(kChar); last_ = -1; edited_ = false; again = true;
            if (held_[PresetBank::LEN]) { std::memcpy(name_, held_, PresetBank::LEN); held_[PresetBank::LEN] = 0; edited_ = heldEdit_; last_ = getInt(kPlatform) * kNumStyles + getInt(kStyle); bank_.fresh = false; listNew_ = nameNew = true; } }
        // Our own pick-lists (the MPC's native menu opens empty for plugins): close after a choice.
        const int op = getInt(kOpen) + 2 * getInt(kOpen2); if (again) shutT_ = (int)sr_; else if (shutT_ > 0) shutT_ = shutT_ > n ? shutT_ - n : -1;   // a list left open in a project closes a second after loading
        const bool shut = op > 0 && (shutT_ < 0 || (open_ == op && last_ >= 0 && last_ != getInt(kPlatform) * kNumStyles + getInt(kStyle))); open_ = op;
        if (again && ask_ >= 0) { ask_ = -1; msg_ = mNone; redraw(kMsg); }
        if (ask_ >= 0 && (ask_ != slot || (askT_ -= n) < 0)) { ask_ = -1; m = mNone; }
        const int combo = getInt(kPlatform) * kNumStyles + getInt(kStyle);
        if (pressed(3, kAuto)) { edited_ = false; last_ = -1; }
        if (bank_.fresh.exchange(false)) { listNew_ = true; if (!edited_) last_ = -1; }
        if (combo != last_ && !edited_) { autoName(); nameNew = posNew = true; }
        last_ = combo;
        if (getInt(kPos) != pos_) { pos_ = mpc::clamp(getInt(kPos), 0, PresetBank::LEN - 1); nameNew = posNew = true; }
        else if (getInt(kChar) != chr_ && !posNew) { chr_ = mpc::clamp(getInt(kChar), 0, (int)std::strlen(kChars) - 1); name_[pos_] = kChars[chr_]; edited_ = nameNew = true; }
        // SAVE writes to the chosen slot, SAVE PRESET on the first page to the first free one.
        int to = pressed(1, kSave) ? slot : -1; const bool quick = pressed(4, kQuick);
        if (quick) { to = -1; for (int i = PresetBank::N - 1; i >= 0; --i) if (!bank_.s[i].used) to = i; if (to < 0) m = mFull; }
        if (to >= 0)
        {
            const int slot = to; Slot& q = bank_.s[slot];
            if (q.used && ask_ != slot) { ask_ = slot; askT_ = (int)(sr_ * 6.0); m = mReplace; }
            else
            {
                ask_ = -1; int e = PresetBank::LEN; while (e > 0 && name_[e - 1] == ' ') --e;
                std::memset(q.name, 0, sizeof q.name);
                if (e) std::memcpy(q.name, name_, (size_t)e); else std::snprintf(q.name, sizeof q.name, "Preset %d", (slot + 1) % 100);
                q.used = true; for (int k = 0; k < NV; ++k) q.v[k] = get(kPre[k]);
                listNew_ = true; saved_ = slot; if (bank_.file.empty()) m = mNoFile; else bank_.write = slot;
                if (quick) { sel = slot; if (!edited_) last_ = -1; }
            }
        }
        if (const int res = bank_.result.exchange(0)) m = res == 1 ? mSaved : mNoFile;
        Slot use; bool ld = false;
        if (pressed(2, kLoad))
        {
            use = bank_.s[slot]; ld = use.used; m = ld ? mLoaded : mEmpty;
            if (ld) { edited_ = nameNew = posNew = true; for (int i = 0, e = (int)std::strlen(use.name); i < PresetBank::LEN; ++i) name_[i] = i < e ? use.name[i] : ' '; }
        }
        if (nameNew) showName();
        const int want = charIndex(name_[pos_]); const bool list = listNew_; listNew_ = false; g.unlock();
        if (posNew) { if (want != getInt(kChar)) tell(kChar, (float)want); chr_ = want; }
        if (shutT_ < 0) shutT_ = 0;
        if (shut) { if (op & 1) tell(kOpen, 0.0f); if (op & 2) tell(kOpen2, 0.0f); open_ = 0; }
        if (sel >= 0 && sel != getInt(kSlot)) tell(kSlot, (float)sel);
        if (nameNew) { if (again) redraw(kName); else bump(kName); }
        if (list) for (int i = 0; i < PresetBank::N; ++i) { if (again) redraw(kList + i); else bump(kList + i); }
        if (m >= 0) say(m, m == mSaved ? saved_ : slot);
        else if (msg_ != mNone && ask_ < 0 && (msgT_ -= n) < 0) say(mNone, 0);   // a message goes away after 5 s
        if (ld)
        {
            for (int k = 0; k < NV; ++k) { const mpc::Param& p = param(kPre[k]); tell(kPre[k], mpc::clamp(use.v[k], p.min, p.max)); }
            key_ = -1; last_ = getInt(kPlatform) * kNumStyles + getInt(kStyle);   // the loaded knobs become this combination's own
        }
    }
    static constexpr const char* kChars = " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-+/&.'";
    PresetBank bank_; char name_[PresetBank::LEN + 1] = {}, shown_[PresetBank::LEN + 4] = {}; int open_ = 0, pos_ = 0, chr_ = 0, last_ = -1, ask_ = -1, askT_ = 0, msgT_ = 0, shutT_ = 0, saved_ = 0;
    char held_[PresetBank::LEN + 1] = {}; bool heldEdit_ = false; bool btn_[5] = {}, edited_ = false, listNew_ = true; std::atomic<bool> resync_{true}; std::atomic<int> msg_{0}, msgSlot_{0};
    void updateTargets()   // once per block
    {
        recall();
        const Style& s = kStyles[mpc::clamp(getInt(kStyle), 0, kNumStyles - 1)]; const Target& t = kTargets[mpc::clamp(getInt(kPlatform), 0, 5)];
        const float am = get(kAmount) * 0.01f; const bool valid = st_[0].load() > 0.5f, match = valid && getBool(kMatch);
        // Instrumental: more density and width, and the vocal range is matched only half as hard (the references have vocals).
        const bool inst = getInt(kTrack) == 1; const float voc = inst ? 0.0f : get(kVocal);
        dens_ = mpc::clamp(get(kDensity) * 0.01f * (0.4f + am), 0.0f, 1.0f); densMid_ = dens_ * (inst ? 1.0f : 0.75f); if (densMid_ > 1.0f) densMid_ = 1.0f; warm_ = mpc::clamp(get(kWarmth) * 0.01f * (0.4f + am), 0.0f, 1.0f);
        inst_ = inst; am_ = am;
        width_ = get(kWidth) * 0.01f; slope_ = 1.0f - 1.0f / s.ratio;
        if (s.atk != lastAtk_)
        { lastAtk_ = s.atk; const float mul[3] = {1.8f, 1.0f, 0.6f}; const float fs = (float)sr_;
          for (int b = 0; b < 3; ++b) { ca_[b] = 1 - std::exp(-1000.0f / (s.atk * mul[b] * fs)); cr_[b] = 1 - std::exp(-1000.0f / (s.rel * mul[b] * fs)); }
          avgC_ = 1 - std::exp(-16.0f / (6.0f * fs)); }
        float want[NB], src[NB];
        for (int b = 0; b < NB; ++b)
        { src[b] = valid ? st_[2 + b].load() : kMeanRef[b];
          float d = s.fixed ? s.ref[b] / 0.6f : match ? s.ref[b] - src[b] : 0.6f * (s.ref[b] - kMeanRef[b]); if (!getBool(kMatch)) d = 0; if (inst && !s.fixed && b >= 4 && b <= 6) d *= 0.5f;
          want[b] = mpc::clamp(d, -5.0f, b == 0 ? 2.0f : 5.0f) * am; }
        const float lo = get(kLow), ai = get(kAir); want[0] += lo; want[1] += lo * 0.7f; want[2] += lo * 0.15f; want[NB - 1] += ai; want[NB - 2] += ai * 0.35f;
        bool ch = snap_; { const float d = voc - vocCur_; if (std::fabs(d) > 0.01f) { vocCur_ = snap_ ? voc : vocCur_ + 0.12f * d; ch = true; } }
        for (int b = 0; b < NB; ++b) { const float d = want[b] - cur_[b]; if (std::fabs(d) > 0.01f) { cur_[b] = snap_ ? want[b] : cur_[b] + 0.12f * d; ch = true; } }
        if (ch)
        {
            for (int b = 0; b < NB; ++b)
            { float g = 0; for (int j = 0; j < NB; ++j) g += inv_[b][j] * cur_[j]; g = mpc::clamp(g, -9.0f, 9.0f); eqOn_[b] = std::fabs(g) > 0.03f; eq_[b].setCoeffs(eqCoeffs(b, g)); }
            // Vocal: a wide bell over the voice range in the centre, a smaller opposite one on the sides.
            vocOn_ = std::fabs(vocCur_) > 0.03f; vocM_.setCoeffs(BiquadCoeffs::peak(sr_, 1700.0f, 0.55f, vocCur_ * 0.8f)); vocS_.setCoeffs(BiquadCoeffs::peak(sr_, 1700.0f, 0.55f, vocCur_ * -0.35f));
            static constexpr float vs[NB] = {0, 0, 0.02f, 0.1f, 0.45f, 0.6f, 0.25f, 0.05f};
            float p0 = 0, p1 = 0; for (int b = 0; b < NB; ++b) { const float p = std::pow(10.0f, (src[b] + kKw[b]) * 0.1f); p0 += p; p1 += p * std::pow(10.0f, (cur_[b] + vocCur_ * vs[b]) * 0.1f); }
            makeup_ = std::sqrt(p0 / p1);
        }
        // drive from the measured loudness curve
        ceil_ = t.ceil; const float goal = t.lufs + get(kLoud), sh = ceil_ - kSimCeil;
        if (measuring_ && !valid) { driveDb_ = 0; }
        else if (!valid) driveDb_ = mpc::clamp(goal + 16.0f, -6.0f, 12.0f);
        else
        {
            const float y = goal - sh; float a = st_[2 + NB].load(), d = kFirstDrive; int k = 1;
            if (y <= a) d += y - a;
            else for (; k < NC; ++k) { const float b = st_[2 + NB + k].load(); if (b >= y) { d = kFirstDrive + kStepDrive * ((float)k - 1 + (y - a) / std::max(0.05f, b - a)); break; } if (b - a < 0.35f) { d = kFirstDrive + kStepDrive * (float)k; break; } a = b; d = kFirstDrive + kStepDrive * (float)k; }
            driveDb_ = d + sh;
        }
        outLufs_ = goal; put(kGoal, goal);
    }

    double sr_ = 44100; int hop_ = 4410, cnt_ = 0, ctl_ = 0, simN_ = 0, pub_ = 0; unsigned w_ = 0;
public:
    std::string testFile_;   // tests only: where the presets go
private:
    std::atomic<float> st_[NS], mem_[NKEY][NK]; std::atomic<int> key_{0}; std::atomic<bool> loaded_{false}; bool playing_ = false, measuring_ = false, done_ = false, snap_ = true;
    KWeight kwIn_, kwOut_, kwSim_; TruePeak tpDet_, tpOut_; Integrator iIn_, iOut_, iSim_[NC]; Slider sIn_, sOut_, sSim_[NC]; std::vector<double> tab_;
    StereoBiquad eq_[NB], ana_[NB], lp1_[2], hp1_[2], lp2_[2], hp2_[2], ap_; Biquad sideHp_, vocM_, vocS_; Biquad bpVm_, bpSm_, bpVs_; bool inst_ = false; float am_ = 0, eV_ = 0, eS_ = 0, eW_ = 0, kS_ = 0, kSt_ = 0, kD_ = 0, kDt_ = 0, cVa_ = 0, cVr_ = 0, cSa_ = 0, cSr_ = 0; long dbgS_ = 0, dbgN_ = 0; bool vocOn_ = false; float vocCur_ = 0, densMid_ = 0; bool eqOn_[NB] = {}; float inv_[NB][NB] = {}, cur_[NB] = {};
    float rl_[RB], rr_[RB], dl_[RB], dr_[RB], box_[LA], dqV_[RB]; unsigned dqI_[RB] = {}, dqH_ = 0, dqT_ = 0;
    float boxSum_ = LA, fast_ = 1, slow_ = 1, relF_ = 0, relS_ = 0, atkS_ = 0, minG_ = 1, maxTp_ = 0, barP_ = 0, barG_ = 1, pkNow_ = -99, grNow_ = 0; int barN_ = 0, barL_[4] = {};
    float env_[3] = {}, cg_[3] = {1, 1, 1}, cgT_[3] = {1, 1, 1}, avg_[3] = {}, ca_[3] = {}, cr_[3] = {}, avgC_ = 0, lastAtk_ = -1;
    float dBox_[LA], dSum_ = LA, dHold_ = 1; int dHoldN_ = 0; bool dryRun_ = true;
    float drv_ = 1, wid_ = 1, dry_ = 0, wet_ = 1, mk_ = 1, makeup_ = 1, driveDb_ = 0, ceil_ = -1, width_ = 1, dens_ = 0, warm_ = 0, slope_ = 0, outLufs_ = -14, runIn_ = -16;
    float simDrive_[NC], simE_[NC], simS_[NC], simP_[NC] = {}; double accIn_ = 0, accOut_ = 0, accSim_[NC] = {}, band_[NB] = {};
    friend struct Probe;
};

MPC_PLUGIN_ENTRY(DmuMaster)
