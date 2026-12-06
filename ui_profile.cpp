#include "ui_profile.h"

#include "native_render.h"
#include "tesmio_api.h"

#include <array>
#include <cstdint>
#include <cstdio>

namespace ui_profile {
namespace {

constexpr unsigned warmupFrames = 90, period = 3, sampleCount = 240;
constexpr auto samplePath = "tesmioloader/republic-ui-timing.csv";

struct Sample {
    const char* surface;
    const char* renderer;
    int windows;
    double cpuMs;
};

struct Queries {
    ID3D11Query* disjoint = nullptr;
    ID3D11Query* start = nullptr;
    ID3D11Query* end = nullptr;
    Sample sample{};
    bool pending = false;
};

const TsmHost* host = nullptr;
LARGE_INTEGER frequency{};
bool f10Down = false, triedQueries = false;
unsigned run = 0, frames = 0, recorded = 0, written = 0;
std::FILE* csv = nullptr;
ID3D11DeviceContext* context = nullptr;
std::array<Queries, 16> queries;

void writeSample(const Sample& sample, double gpuMs)
{
    std::fprintf(csv, "%u,%s,%s,%d,%.5f,%.5f\n", run, sample.surface, sample.renderer,
                 sample.windows, sample.cpuMs, gpuMs);
    ++written;
}

void collect(ID3D11DeviceContext* immediate)
{
    for (auto& query : queries) {
        if (!query.pending) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT range{};
        UINT64 start = 0, end = 0;
        constexpr unsigned flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
        if (immediate == context && context) {
            const auto a = context->GetData(query.disjoint, &range, sizeof range, flags);
            const auto b = context->GetData(query.start, &start, sizeof start, flags);
            const auto c = context->GetData(query.end, &end, sizeof end, flags);
            if (a == S_FALSE || b == S_FALSE || c == S_FALSE) continue;
            if (a != S_OK || b != S_OK || c != S_OK) range.Frequency = 0;
        }
        const double gpuMs = range.Disjoint || !range.Frequency || end < start
            ? -1.0 : 1000.0 * double(end - start) / double(range.Frequency);
        writeSample(query.sample, gpuMs);
        query.pending = false;
    }
}

bool makeQuery(ID3D11Device* device, D3D11_QUERY type, ID3D11Query** result)
{
    const D3D11_QUERY_DESC info{type, 0};
    return SUCCEEDED(device->CreateQuery(&info, result));
}

void prepareQueries(ID3D11DeviceContext* immediate)
{
    if (triedQueries || !immediate) return;
    triedQueries = true;
    ID3D11Device* device = nullptr;
    immediate->GetDevice(&device);
    bool ready = device != nullptr;
    for (auto& query : queries) {
        if (!ready) break;
        ready = makeQuery(device, D3D11_QUERY_TIMESTAMP_DISJOINT, &query.disjoint)
            && makeQuery(device, D3D11_QUERY_TIMESTAMP, &query.start)
            && makeQuery(device, D3D11_QUERY_TIMESTAMP, &query.end);
    }
    if (device) device->Release();
    if (ready) context = immediate;
    else for (auto& query : queries) {
        if (query.disjoint) query.disjoint->Release();
        if (query.start) query.start->Release();
        if (query.end) query.end->Release();
        query = {};
    }
    host->log("Republic UI profiler  D3D11 timestamps %s", ready ? "available" : "unavailable");
}

int openWindows(const void* game)
{
    const auto* base = static_cast<const unsigned char*>(game);
    const auto first = *reinterpret_cast<const uintptr_t*>(base + 0xcb60);
    const auto end = *reinterpret_cast<const uintptr_t*>(base + 0xcb68);
    return end >= first && end - first < 8192 ? int((end - first) / sizeof(void*)) : -1;
}

LONGLONG now()
{
    LARGE_INTEGER tick{};
    QueryPerformanceCounter(&tick);
    return tick.QuadPart;
}

bool startRun()
{
    csv = std::fopen(samplePath, run ? "a" : "w");
    if (!csv) {
        host->log("Republic UI profiler  couldn't open %s", samplePath);
        return false;
    }
    if (!run) std::fputs("run,surface,renderer,open_windows,cpu_wall_ms,gpu_ms\n", csv);
    frames = recorded = written = 0;
    host->log("Republic UI profiler  run %u started", ++run);
    return true;
}

} // namespace

void initialize(const TsmHost* loader, const char* preferencesFile)
{
    if (GetPrivateProfileIntA("Profiler", "Enabled", 0, preferencesFile) &&
        QueryPerformanceFrequency(&frequency)) {
        host = loader;
        host->log("Republic UI profiler  press F10 to record %u samples", sampleCount);
    }
}

Frame::Frame(const char* name, bool enabled, const void* game)
    : surface(name), renderer(enabled ? "handoff" : "stock")
{
    if (!host) return;
    if (live_ui::takeToggle(VK_F10, f10Down) && !csv && !startRun()) return;
    if (!csv) return;
    auto* immediate = live_ui::immediateContext(host);
    collect(immediate);
    if (written == sampleCount) {
        std::fclose(csv);
        csv = nullptr;
        host->log("Republic UI profiler  run %u complete (%u samples)", run, written);
        return;
    }
    if (++frames < warmupFrames || frames % period || recorded == sampleCount) return;
    ++recorded;
    if (game) windows = openWindows(game);
    prepareQueries(immediate);
    if (context && context == immediate) {
        for (size_t i = 0; i < queries.size(); ++i) {
            auto& query = queries[i];
            if (query.pending) continue;
            slot = int(i);
            context->Begin(query.disjoint);
            context->End(query.start);
            break;
        }
    }
    start = now();
}

Frame::~Frame()
{
    if (!start) return;
    const Sample sample{surface, renderer, windows, 1000.0 * double(now() - start) / double(frequency.QuadPart)};
    if (slot < 0) {
        writeSample(sample, -1.0);
        return;
    }
    auto& query = queries[size_t(slot)];
    context->End(query.end);
    context->End(query.disjoint);
    query.sample = sample;
    query.pending = true;
}

} // namespace ui_profile
