#include "Perf.h"

#ifdef SPOTIVITA_DEVKIT

#include <malloc.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <algorithm>
#include <mutex>  // NOLINT
#include <string>
#include <vector>

namespace Perf {
namespace {

struct Thread {
    std::string name;
    SceUID id;
};

std::mutex g_mutex;
std::vector<Thread> g_threads;

// GUI thread. `report` runs there too.
const uint64_t LATE_US = 20000;   // one refresh missed
uint64_t g_frames = 0, g_late = 0, g_startedAt = 0, g_worstGap = 0;
Frame g_sum, g_worst;

uint64_t total(const Frame &f) { return f.tick + f.build + f.gpu + f.submit + f.swap; }

std::string json(const Frame &f) {
    return "{\"tick\":" + std::to_string(f.tick) + ",\"build\":" + std::to_string(f.build) +
           ",\"gpu\":" + std::to_string(f.gpu) + ",\"submit\":" + std::to_string(f.submit) +
           ",\"swap\":" + std::to_string(f.swap) + "}";
}

}  // namespace

void add_thread(const char *name) {
    std::lock_guard<std::mutex> guard(g_mutex);
    g_threads.push_back({name, sceKernelGetThreadId()});
}

void add_frame(const Frame &f, bool follows) {
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (follows) {
        const uint64_t gap = now - g_startedAt;
        if (gap > LATE_US) g_late++;
        g_worstGap = std::max(g_worstGap, gap);
    }
    g_startedAt = now;
    g_frames++;
    g_sum.tick += f.tick;
    g_sum.build += f.build;
    g_sum.gpu += f.gpu;
    g_sum.submit += f.submit;
    g_sum.swap += f.swap;
    if (total(f) > total(g_worst)) g_worst = f;
}

std::string report() {
    std::string out = "{\"time_us\":" + std::to_string(sceKernelGetProcessTimeWide()) +
        ",\"arm_mhz\":" + std::to_string(scePowerGetArmClockFrequency()) +
        ",\"bus_mhz\":" + std::to_string(scePowerGetBusClockFrequency()) +
        ",\"gpu_mhz\":" + std::to_string(scePowerGetGpuClockFrequency()) +
        ",\"heap\":" + std::to_string(mallinfo().uordblks) +
        ",\"frames\":" + std::to_string(g_frames) + ",\"late\":" + std::to_string(g_late) +
        ",\"worst_gap\":" + std::to_string(g_worstGap) +
        ",\"sum\":" + json(g_sum) + ",\"worst\":" + json(g_worst) + ",\"threads\":[";
    g_frames = g_late = g_worstGap = 0;
    g_sum = g_worst = Frame();
    std::lock_guard<std::mutex> guard(g_mutex);
    bool first = true;
    for (size_t i = 0; i < g_threads.size();) {
        SceKernelThreadInfo info{};
        info.size = sizeof(info);
        if (sceKernelGetThreadInfo(g_threads[i].id, &info) < 0) {
            g_threads.erase(g_threads.begin() + i);   // it ended
            continue;
        }
        if (!first) out += ",";
        first = false;
        out += "{\"name\":\"" + g_threads[i].name + "\",\"id\":" + std::to_string(g_threads[i].id) +
               ",\"priority\":" + std::to_string(info.currentPriority) +
               ",\"cpu_us\":" + std::to_string(info.runClocks) +
               ",\"wakes\":" + std::to_string(info.threadReleaseCount) +
               ",\"preempted\":" + std::to_string(info.threadPreemptCount) + "}";
        i++;
    }
    return out + "]}";
}

}  // namespace Perf

#endif
