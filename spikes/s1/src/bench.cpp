// Spike S1 - s1_bench: single-thread step and replay cost (ADR-003 "Cost", ADR-004 budgets).
// MUST be run on a quiet machine: numbers taken while other builds run are invalid.
//   taskset -c 2 ./s1_bench > bench.json        (pin to one core, performance governor, no other load)
// Options: --ticks N (6000) --warmup N (600) --replays N (400) --impl A|B|AB (AB) --cv-predictive M (0.1) --smoke
#include "scenarios.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace s1;
using Clock = std::chrono::steady_clock;

namespace {

struct Stats { double mean = 0, p50 = 0, p95 = 0, p99 = 0, max = 0; };

Stats summarise(std::vector<double> v)
{
    Stats s;
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (double x : v) sum += x;
    s.mean = sum / (double)v.size();
    auto pct = [&](double p) {
        size_t idx = (size_t)(p * (double)v.size());
        if (idx >= v.size()) idx = v.size() - 1;
        return v[idx];
    };
    s.p50 = pct(0.50);
    s.p95 = pct(0.95);
    s.p99 = pct(0.99);
    s.max = v.back();
    return s;
}

double usSince(Clock::time_point t0, Clock::time_point t1)
{
    return std::chrono::duration<double, std::micro>(t1 - t0).count();
}

void printStats(const char* name, const Stats& s, bool last)
{
    std::printf("      \"%s\": {\"mean\": %.2f, \"p50\": %.2f, \"p95\": %.2f, \"p99\": %.2f, \"max\": %.2f}%s\n", name, s.mean,
                s.p50, s.p95, s.p99, s.max, last ? "" : ",");
}

void nextInputs(Harness& h, Mixed& m)
{
    InputCmd in[kMaxKarts];
    mixedInputs(h, m, in);
    std::memcpy(h.in, in, sizeof(h.in));
}

} // namespace

int main(int argc, char** argv)
{
    int ticks = 6000, warmup = 600, replays = 400;
    bool smoke = false;
    const char* implSel = "AB";
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) ticks = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--warmup") && i + 1 < argc) warmup = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--replays") && i + 1 < argc) replays = std::atoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--impl") && i + 1 < argc) implSel = argv[++i];
        else if (!std::strcmp(argv[i], "--smoke")) smoke = true;
        else if (!std::strcmp(argv[i], "--cv-predictive") && i + 1 < argc) defaultDef().cvPredictive = (float)std::atof(argv[++i]);
        else { std::fprintf(stderr, "usage: s1_bench [--ticks N] [--warmup N] [--replays N] [--impl A|B|AB] [--cv-predictive M] [--smoke]\n"); return 2; }
    }
    if (smoke) { ticks = 30; warmup = 4; replays = 3; }
    pinFloatingPoint();
    std::fprintf(stderr,
                 "s1_bench: run ONLY on a quiet machine (no builds/browsers), pinned to one core, e.g.\n"
                 "  sudo cpupower frequency-set -g performance   # if available\n"
                 "  taskset -c 2 ./s1_bench > bench.json\n"
                 "Budgets (ADR-004): step <=100us typical (8 karts+20 entities), <=150us worst (64 entities),\n"
                 "replay of 19 ticks (restore + 19 steps) <=3000us.\n");

    struct Config { Impl impl; int entities; int site; };
    std::vector<Config> configs;
    for (Impl impl : {Impl::A_CV, Impl::B_Own}) {
        if (std::strchr(implSel, impl == Impl::A_CV ? 'A' : 'B') == nullptr) continue;
        for (int site : {0, 1})
            for (int ents : {20, 64}) configs.push_back({impl, ents, site});
    }

    if (!smoke) {
        std::printf("{\n  \"note\": \"single thread; valid only on a quiet machine; times in microseconds\",\n");
        std::printf("  \"build\": {\"jolt\": \"v5.6.0\", \"cross_platform_deterministic\": true, \"compiler\": \"%s\", \"date\": \"%s\"},\n",
                    __VERSION__, __DATE__);
        std::printf("  \"cv_predictive\": %.3f,\n", defaultDef().cvPredictive);
        std::printf("  \"budgets_us\": {\"step_typical\": 100, \"step_worst\": 150, \"replay19\": 3000},\n  \"results\": [\n");
    }
    for (size_t c = 0; c < configs.size(); ++c) {
        const Config& cfg = configs[c];
        gSite = cfg.site;
        Harness h(cfg.impl);
        setupMixed(h, cfg.entities);
        Mixed m;
        initMixedGen(m);
        for (int t = 0; t < warmup; ++t) { nextInputs(h, m); h.tick(); }

        // Per-step cost (includes snapshot quantisation on even ticks, as server and client both do).
        std::vector<double> step;
        step.reserve((size_t)ticks);
        for (int t = 0; t < ticks; ++t) {
            nextInputs(h, m);
            Clock::time_point t0 = Clock::now();
            h.tick();
            step.push_back(usSince(t0, Clock::now()));
        }
        int liveEnts = 0;
        for (const EntityState& e : h.w.s.ents) liveEnts += e.active ? 1 : 0;

        // Correction cost: restore a snapshot (incl. CharacterVirtual blobs for A) + replay 19 ticks.
        std::vector<double> replay;
        replay.reserve((size_t)replays);
        std::array<std::array<InputCmd, kMaxKarts>, 19> rin;
        Snapshot snap;
        for (int r = 0; r < replays; ++r) {
            if (h.w.s.tick % 2) { nextInputs(h, m); h.tick(); }
            takeSnapshot(h.w, snap);
            for (int i = 0; i < 19; ++i) mixedInputs(h, m, rin[(size_t)i].data());
            Clock::time_point t0 = Clock::now();
            restoreSnapshot(h.w, snap, true);
            for (int i = 0; i < 19; ++i) {
                std::memcpy(h.in, rin[(size_t)i].data(), sizeof(h.in));
                h.tick();
            }
            replay.push_back(usSince(t0, Clock::now()));
            for (int i = 0; i < 7; ++i) { nextInputs(h, m); h.tick(); }
        }
        if (smoke) {
            std::printf("smoke ok: impl=%s site=%s entities=%d live=%d steps=%zu replays=%zu (timings suppressed)\n",
                        implName(cfg.impl), siteName(), cfg.entities, liveEnts, step.size(), replay.size());
            continue;
        }
        std::printf("    {\"impl\": \"%s\", \"site\": \"%s\", \"karts\": 8, \"entities\": %d, \"live_entities_end\": %d,\n",
                    implName(cfg.impl), siteName(), cfg.entities, liveEnts);
        std::printf("     \"ticks\": %d, \"replays\": %d,\n", ticks, replays);
        printStats("step_us", summarise(step), false);
        printStats("replay19_us", summarise(replay), true);
        std::printf("    }%s\n", c + 1 < configs.size() ? "," : "");
    }
    if (!smoke) std::printf("  ]\n}\n");
    return 0;
}
