#pragma once

#include <string>
#include <vector>

namespace r1 {

struct Summary {
    int count = 0;
    double avg = 0, p50 = 0, p95 = 0, p99 = 0, max = 0;
};
Summary summarize(std::vector<double> values);

// Tiny JSON writer: enough for one flat-ish report.
class Json {
public:
    Json& begin(const char* key = nullptr);  // object
    Json& end();
    Json& beginArray(const char* key);
    Json& endArray();
    Json& num(const char* key, double v, int decimals = 3);
    Json& integer(const char* key, long long v);
    Json& boolean(const char* key, bool v);
    Json& str(const char* key, const std::string& v);
    Json& summary(const char* key, const Summary& s);
    Json& pair(const char* key, int a, int b);
    const std::string& text() const { return out_; }

private:
    void sep(const char* key);
    std::string out_;
    std::vector<bool> first_;
};

// Read-only snapshot of power/frequency state (sysfs), so a benchmark result
// carries the conditions it ran under.
struct SystemSnapshot {
    std::string platformProfile, governor, epp, noTurbo, acOnline, kernel;
    int gpuMinMhz = -1, gpuMaxMhz = -1, gpuRp0Mhz = -1, gpuBoostMhz = -1;
};
SystemSnapshot readSystem();
int readGpuActualMhz();  // -1 if unavailable

} // namespace r1
