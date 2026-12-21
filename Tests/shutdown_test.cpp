// Host-side test for releasing the chunk wiring before volumes unmount.
//
// Run from the repository root:
//   clang++ -std=c++17 -I Tests/stubs -DPRODUCT_NAME=RealtekUVCFix \
//     -DMODULE_VERSION=0.0.0 Tests/shutdown_test.cpp -o /tmp/shutdown_test && /tmp/shutdown_test

#include "../RealtekUVCFix/kern_start.cpp"

#include <cstdio>
#include <vector>

static VnodeStub *const cacheVnodeStub = reinterpret_cast<VnodeStub *>(0x1000);
static int failures = 0;

static void check(bool ok, const char *what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

static void passThrough(vnode_t, memory_object_t, memory_object_offset_t,
                        const void *, int *, int *, int *) {}

static void *getObject(vnode_t, int) { return reinterpret_cast<void *>(0x4000); }

static upl_t madeUpls[8];
static int madeUplCount = 0;

static kern_return_t iopl(void *, uint64_t offset, uint32_t size, upl_t *upl, void *,
                          unsigned int *, upl_control_flags_t, uint16_t) {
    recordEvent('W', offset, size);
    *upl = reinterpret_cast<upl_t>(0x5000 + 0x10 * madeUplCount);
    madeUpls[madeUplCount++] = *upl;
    return KERN_SUCCESS;
}

// Records each forwarded stage and how many UPLs were committed by then.
static int forwardedStages[8];
static int commitsWhenForwarded[8];
static int forwardCount = 0;

static void originalShutdown(int, int stage) {
    forwardedStages[forwardCount] = stage;
    commitsWhenForwarded[forwardCount++] = committedUplCount;
}

static void loadPage(uint64_t pageOffset, const uint8_t *original, size_t size) {
    std::vector<uint8_t> page(PAGE_SIZE, 0xCC);
    memcpy(page.data() + 0x100, original, size);
    patchedCsValidatePage(cacheVnodeStub, nullptr, pageOffset, page.data(), nullptr, nullptr, nullptr);
}

static int timesCommitted(upl_t upl) {
    int n = 0;
    for (int i = 0; i < committedUplCount; i++)
        n += committedUpls[i] == upl;
    return n;
}

int main() {
    originalCsValidatePage = reinterpret_cast<mach_vm_address_t>(passThrough);
    originalShutdownNotification = reinterpret_cast<mach_vm_address_t>(originalShutdown);
    sharedCacheVnode = cacheVnodeStub;
    ubcGetObject = getObject;
    objectIoplRequest = iopl;
    wireLock = IOLockAlloc();
    wireCall = thread_call_allocate(wireChunks, nullptr);

    loadPage(0x446000, irColdCallOriginal, sizeof(irColdCallOriginal));
    loadPage(0x459000, irFallbackOriginal, sizeof(irFallbackOriginal));
    wireChunks(nullptr, nullptr);
    check(madeUplCount == 2 && vnodeRefCount == 1, "two chunks are wired under one vnode reference");

    patchedShutdownNotification(0, 0);
    patchedShutdownNotification(0, 2);
    check(committedUplCount == 0 && vnodeReleCount == 0 && threadCallCancels == 0,
          "stages other than 1 release nothing");
    check(forwardCount == 2 && forwardedStages[0] == 0 && forwardedStages[1] == 2,
          "stages other than 1 are forwarded");

    patchedShutdownNotification(0, 1);
    check(committedUplCount == 2 && timesCommitted(madeUpls[0]) == 1 && timesCommitted(madeUpls[1]) == 1,
          "stage 1 commits every kept UPL exactly once");
    check(vnodeReleCount == 1, "stage 1 releases the cache vnode once");
    check(threadCallCancels == 1, "stage 1 cancels the pending wiring call");
    check(forwardCount == 3 && forwardedStages[2] == 1 && commitsWhenForwarded[2] == 2,
          "stage 1 is forwarded after the wiring is released");

    patchedShutdownNotification(0, 1);
    check(committedUplCount == 2 && vnodeReleCount == 1 && forwardCount == 4,
          "a second stage 1 releases nothing but is still forwarded");

    int events = kernelEventCount;
    loadPage(0x488000, tahoeOriginal, sizeof(tahoeOriginal));
    wireChunks(nullptr, nullptr);
    check(kernelEventCount == events && madeUplCount == 2 && vnodeRefCount == 1,
          "nothing is wired after shutdown starts");

    printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
