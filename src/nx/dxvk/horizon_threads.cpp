#include <switch.h>
#include <pthread.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <new>
#include "horizon_threads.h"

// Shader compilation needs larger stacks than libnx's 128 KiB default.
extern "C" int __real_pthread_create(pthread_t*, const pthread_attr_t*, void*(*)(void*), void*);
namespace {
struct WorkerCores {
    u64 mask = 0;
    u64 shared = 0;      // cores for renderer threads; 0 leaves them as created
    bool core3 = false;

    WorkerCores() {
        const Result coresResult = svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
        if (R_FAILED(coresResult)) mask = 0;
#ifdef KISAK_NX2
        shared = mask;
#else
        u64 priorities = 0;
        const Result priorityResult = svcGetInfo(&priorities, InfoType_PriorityMask, CUR_PROCESS_HANDLE, 0);
        shared = (mask & 7) == 7 ? 7 : 0;
        core3 = R_SUCCEEDED(coresResult) && R_SUCCEEDED(priorityResult)
            && (mask & 8) && (mask & 7) && (priorities & (u64(1) << 63));
#endif
    }
};

const WorkerCores& workerCores() {
    static const WorkerCores cores;
    return cores;
}

struct Start { void*(*entry)(void*); void* argument; };
void* rendererThreadEntry(void* opaque) {
    const Start start=*static_cast<Start*>(opaque);
    delete static_cast<Start*>(opaque);
    Result result=svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2c);
    if (R_FAILED(result)) std::fprintf(stderr,"[nx-dxvk] worker priority failed: %08x\n",unsigned(result));
    // Any of the application cores. libnx starts a pthread on the process's
    // default core (0) with only that core in its mask, which put DXVK's and Mesa's
    // threads on the main thread's core when core 3 was not available.
    const auto& cores = workerCores();
    if (cores.shared)
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, cores.shared);
    return start.entry(start.argument);
}
}

extern "C" void NX_DxvkInitThreadAffinity() {
    (void)workerCores();
}

extern "C" void NX_DxvkSetThreadName(const char* name) {
    const bool isWriter = !std::strcmp(name, "dxvk-writer") || std::strstr(name, "cache");
    const bool isCompiler = !std::strcmp(name, "dxvk-pcompiler") || !std::strcmp(name, "dxvk-dyasync")
        || std::strstr(name, "shader");
    const bool isCs = !std::strcmp(name, "dxvk-cs");
    const bool isSubmit = !std::strcmp(name, "dxvk-submit");
    const bool isQueue = !std::strcmp(name, "dxvk-queue");
    const bool isHotPipe = isCs || isSubmit || isQueue;
    // Strict priority hierarchy on Horizon (lower = higher priority):
    //   0x29: nx_snd audio mixer (zero underruns)
    //   0x2A: Render Backend (Core 1)
    //   0x2B: dxvk-cs & dxvk-submit (Core 2)
    //   0x2C: Main thread (Core 0), Server thread (Core 2), dxvk-queue (Core 2)
    //   0x32: Async pipeline / shader compilers (never preempts gameplay/frame!)
    //   0x3B: dxvk-writer (or Core 3 @ 63)
    const int priority = isWriter ? 0x3b
        : isCompiler ? 0x32
        : (isCs || isSubmit) ? 0x2b
        : isQueue ? 0x2c
        : 0x2c;
    Result result = svcSetThreadPriority(CUR_THREAD_HANDLE, priority);
    if (R_FAILED(result)) std::fprintf(stderr, "[nx-dxvk] %s priority failed: %08x\n", name, unsigned(result));
    // Rebalance Switch 1's 3 app cores: Core 0 = Main, Core 1 = Backend (0x2A),
    // Core 2 = dxvk-cs (0x2B) / dxvk-submit (0x2C) / Server & dxvk-queue (0x2D)
    // & compilers (0x32), all with shared mask 0x7 so Horizon can work-steal.
    const u64 shared = workerCores().shared;
    if (isHotPipe || isCompiler) {
#ifdef KISAK_NX2
        const int core = shared ? 63 - __builtin_clzll(shared) : 1;
#else
        const int core = 2;
#endif
        if (shared & (u64(1) << core))
            svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, shared);
    }
    if (std::strcmp(name, "dxvk-writer") || !workerCores().core3) return;

    s32 previousPriority = 0;
    result = svcGetThreadPriority(&previousPriority, CUR_THREAD_HANDLE);
    if (R_SUCCEEDED(result)) result = svcSetThreadPriority(CUR_THREAD_HANDLE, 63);
    if (R_FAILED(result)) return;
    result = svcSetThreadCoreMask(CUR_THREAD_HANDLE, 3, 8);
    if (R_FAILED(result))
        svcSetThreadPriority(CUR_THREAD_HANDLE, previousPriority);
}

extern "C" int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attributes,
                                      void*(*entry)(void*), void* argument) {
    pthread_attr_t attr;
    int error=0;
    if (attributes) attr=*attributes;
    else if ((error=pthread_attr_init(&attr))) return error;
    void* suppliedStack=nullptr;
    size_t stackSize=0;
    error=pthread_attr_getstack(&attr,&suppliedStack,&stackSize);
    if (!error && !suppliedStack && stackSize<2*1024*1024)
        error=pthread_attr_setstacksize(&attr,2*1024*1024);
    Start* start=nullptr;
    if (!error) {
        start=new(std::nothrow) Start{entry,argument};
        if (!start) error=ENOMEM;
    }
    if (!error) error=__real_pthread_create(thread,&attr,rendererThreadEntry,start);
    if (error) delete start;
    if (!attributes) pthread_attr_destroy(&attr);
    return error;
}
