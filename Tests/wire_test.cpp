// Host-side test for wiring the compression chunks that hold patched pages.
//
// Run from the repository root:
//   clang++ -std=c++17 -I Tests/stubs -DPRODUCT_NAME=RealtekUVCFix \
//     -DMODULE_VERSION=0.0.0 Tests/wire_test.cpp -o /tmp/wire_test && /tmp/wire_test

#include "../RealtekUVCFix/kern_start.cpp"

#include <cstdio>
#include <vector>

static VnodeStub *const cacheVnodeStub = reinterpret_cast<VnodeStub *>(0x1000);
static int failures = 0;
static int failNextIopl = 0;

static void check(bool ok, const char *what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

static void passThrough(vnode_t, memory_object_t, memory_object_offset_t,
                        const void *, int *, int *, int *) {}

static void *getObject(vnode_t, int) { return reinterpret_cast<void *>(0x4000); }

static uint64_t lastIoplFlags = 0;
static int lastIoplTag = 0;

static kern_return_t iopl(void *, uint64_t offset, uint32_t size, upl_t *upl, void *,
                          unsigned int *, upl_control_flags_t flags, uint16_t tag) {
    lastIoplFlags = flags;
    lastIoplTag = tag;
    if (failNextIopl > 0) {
        failNextIopl--;
        *upl = nullptr;
        return KERN_MEMORY_ERROR;
    }
    recordEvent('W', offset, size);
    *upl = reinterpret_cast<upl_t>(0x5000);
    return KERN_SUCCESS;
}

// Validates a page holding `original` at `pageOffset` in the cache file.
static void loadPage(uint64_t pageOffset, const uint8_t *original, size_t size) {
    std::vector<uint8_t> page(PAGE_SIZE, 0xCC);
    memcpy(page.data() + 0x100, original, size);
    patchedCsValidatePage(cacheVnodeStub, nullptr, pageOffset, page.data(), nullptr, nullptr, nullptr);
}

static int countEvents(char kind) {
    int n = 0;
    for (int i = 0; i < kernelEventCount; i++)
        n += kernelEvents[i].kind == kind;
    return n;
}

int main() {
    originalCsValidatePage = reinterpret_cast<mach_vm_address_t>(passThrough);
    sharedCacheVnode = cacheVnodeStub;
    ubcGetObject = getObject;
    objectIoplRequest = iopl;
    wireLock = IOLockAlloc();
    wireCall = thread_call_allocate(wireChunks, nullptr);

    loadPage(0x446000, irColdCallOriginal, sizeof(irColdCallOriginal));
    check(threadCallEnters == 1, "first patch schedules chunk wiring");

    wireChunks(nullptr, nullptr);
    check(kernelEventCount == 2 &&
          kernelEvents[0].kind == 'R' && kernelEvents[0].offset == 0x440000 && kernelEvents[0].size == 0x10000 &&
          kernelEvents[1].kind == 'W' && kernelEvents[1].offset == 0x440000 && kernelEvents[1].size == 0x10000,
          "chunk is read through the file before it is wired");
    check(lastIoplFlags == (UPL_SET_IO_WIRE | UPL_SET_LITE | UPL_SET_INTERNAL | UPL_COPYOUT_FROM) &&
          lastIoplTag == VM_KERN_MEMORY_FILE,
          "chunk is wired read-only");

    loadPage(0x459000, irFallbackOriginal, sizeof(irFallbackOriginal));
    loadPage(0x45c000, irHelperOriginal, sizeof(irHelperOriginal));
    wireChunks(nullptr, nullptr);
    check(countEvents('W') == 2 && kernelEvents[kernelEventCount - 1].offset == 0x450000,
          "two sites in one chunk wire it once");

    int before = kernelEventCount;
    loadPage(0x446000, irColdCallOriginal, sizeof(irColdCallOriginal));
    wireChunks(nullptr, nullptr);
    check(kernelEventCount == before, "a wired chunk is not wired again");

    failNextIopl = 1;
    loadPage(0x488000, tahoeOriginal, sizeof(tahoeOriginal));
    wireChunks(nullptr, nullptr);
    check(threadCallDelayedEnters == 1 && countEvents('W') == 2, "failed wiring is retried later");
    wireChunks(nullptr, nullptr);
    check(countEvents('W') == 3 && kernelEvents[kernelEventCount - 1].offset == 0x480000,
          "retry wires the chunk");

    printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
