// User presets: 8 named slots in one file next to the plugin folder, so they work in every project and survive updates.
// The audio thread never waits: it takes the lock only if it is free, and a background thread does all the file work.
struct Slot { bool used = false; char name[21] = {}; float v[24] = {}; };
struct PresetBank
{
    static constexpr int N = 8, LEN = 20, MAXV = 24;
    std::mutex m; Slot s[N]; int nv = 0;                                 // guarded by m
    std::string file;                                                    // empty: keep the presets in memory only
    std::atomic<int> write{-1}, result{0}; std::atomic<bool> fresh{false}, quit{false}; std::thread th; long long stamp = -1;
    ~PresetBank() { quit = true; if (th.joinable()) th.join(); }
    static void f32(std::vector<uint8_t>& o, float f) { uint8_t b[4]; std::memcpy(b, &f, 4); o.insert(o.end(), b, b + 4); }
    long long mark() const { struct stat st; return stat(file.c_str(), &st) == 0 ? ((long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec) ^ ((long long)st.st_ino << 20) : -1; }
    bool read(Slot* out) const                                           // false: no file or not ours
    {
        std::FILE* f = std::fopen(file.c_str(), "rb"); if (!f) return false;
        std::vector<uint8_t> d(8192); d.resize(std::fread(d.data(), 1, d.size(), f)); std::fclose(f);
        if (d.size() < 7 || std::memcmp(d.data(), "DMUP", 4) != 0 || d[4] != 1) return false;
        const int n = d[5], k = d[6]; const size_t rec = 1 + LEN + 4 * (size_t)k; if (k > MAXV || d.size() < 7 + rec * n) return false;
        for (int i = 0; i < std::min(n, N); ++i)
        { const uint8_t* p = d.data() + 7 + rec * i; Slot t; t.used = p[0] == 1; std::memcpy(t.name, p + 1, LEN); std::memcpy(t.v, p + 1 + LEN, 4 * (size_t)k);
          for (int j = 0; j < k; ++j) if (!std::isfinite(t.v[j])) t.used = false;
          for (char* c = t.name; *c; ++c) if (*c < 32 || *c > 126) *c = ' ';
          out[i] = t; }
        return true;
    }
    bool save(const Slot* in) const
    {
        std::vector<uint8_t> d = {'D', 'M', 'U', 'P', 1, (uint8_t)N, (uint8_t)nv};
        for (int i = 0; i < N; ++i) { d.push_back(in[i].used); d.insert(d.end(), in[i].name, in[i].name + LEN); for (int j = 0; j < nv; ++j) f32(d, in[i].v[j]); }
        const std::string tmp = file + ".tmp"; std::FILE* f = std::fopen(tmp.c_str(), "wb"); if (!f) return false;
        bool ok = std::fwrite(d.data(), 1, d.size(), f) == d.size(); ok = std::fflush(f) == 0 && ok; ::fsync(fileno(f)); std::fclose(f);
        if (ok && std::rename(tmp.c_str(), file.c_str()) != 0) { std::remove(file.c_str()); ok = std::rename(tmp.c_str(), file.c_str()) == 0; }
        if (!ok) std::remove(tmp.c_str()); return ok;
    }
    void start(int values, const std::string& path)
    {
        if (th.joinable()) return; nv = values; file = path; if (file.empty()) return;
        { Slot t[N]; if (read(t)) { std::lock_guard<std::mutex> g(m); for (int i = 0; i < N; ++i) s[i] = t[i]; } stamp = mark(); fresh = true; }
        th = std::thread([this] { for (int c = 0; !quit; ++c)
        {
            const int w = write.exchange(-1);
            if (w >= 0)                                                  // merge: another copy of the plugin may have saved other slots
            { Slot t[N], mine; { std::lock_guard<std::mutex> g(m); mine = s[w]; for (int i = 0; i < N; ++i) t[i] = s[i]; }
              read(t); t[w] = mine; const bool ok = save(t); { std::lock_guard<std::mutex> g(m); for (int i = 0; i < N; ++i) if (i != w) s[i] = t[i]; } stamp = mark(); fresh = true; result = ok ? 1 : 2; }
            else if (c % 10 == 0) { const long long k = mark(); if (k != stamp) { stamp = k; Slot t[N]; if (read(t)) { std::lock_guard<std::mutex> g(m); for (int i = 0; i < N; ++i) s[i] = t[i]; fresh = true; } } }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        } });
    }
};
