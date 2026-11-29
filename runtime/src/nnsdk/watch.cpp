// Vigilancia de escrituras (ver watch.h). Cada página de 4 KB del memfd del heap lleva una versión y su estado:
// vigilada (alguien la copió y la quiere ver cambiar) y abierta (vigilada pero escribible: pudo cambiar sin saltar).
// Una escritura en una página vigilada y cerrada salta aquí: se abre la página en esa dirección y sube su versión.
// collect() vuelve a cerrar las abiertas (en todas sus direcciones conocidas) antes de que el executor las copie.
// Un cerrojo de espera activa ordena el manejador de la señal y collect(); nadie lo tiene mucho rato ni espera dentro.

#include "nnsdk/watch.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <time.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "nnsdk/nvn/flags.h"
#include "nnsdk/ini.h"

namespace nnsdk::watch {
namespace {

constexpr uintptr_t kPage = 4096;
constexpr uint8_t kWatched = 1, kOpen = 2, kAliased = 4;  // kAliased: algún pool virtual la ve en otra dirección
constexpr uint64_t kZeroKey = 0xFFFFFFFF00000000ull;     // página de un pool virtual sin nada mapeado

uintptr_t g_map = 0;
size_t g_size = 0;
std::atomic<uint32_t>* g_version = nullptr;
std::atomic<uint8_t>* g_state = nullptr;

struct VirtualRange {
    uintptr_t base = 0;
    size_t size = 0;
    std::atomic<uint32_t>* pages = nullptr;  // página del heap + 1 que se ve en cada página (0: ceros)
};
constexpr int kMaxVirtual = 8;
VirtualRange g_virtual[kMaxVirtual];
std::atomic<int> g_virtual_count{0};

std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
struct Lock {
    Lock() {
        while (g_lock.test_and_set(std::memory_order_acquire)) {
        }
    }
    ~Lock() { g_lock.clear(std::memory_order_release); }
};

// The pool addresses that see each heap page (under g_lock). collect() closes them along with the heap address, so a
// write through any of them is caught. Before, a heap page seen by a pool was marked for good (kAliased) and treated as
// changed at every check: as the game's streaming mapped more of the heap into its pools during a session, more and
// more of the buffers mirrored by the executor were copied whole every frame (an Adreno 725 went from 30 to 22 fps
// after 40 minutes of a hunt, with "copia a espejos" doubling; a restart put it back). Now kAliased goes when the last
// pool address that saw the page is mapped to something else.
std::unordered_map<int64_t, std::vector<uintptr_t>>* g_aliases = nullptr;

void unalias(int64_t h, uintptr_t address) {
    auto it = g_aliases->find(h);
    if (it == g_aliases->end()) return;
    std::vector<uintptr_t>& v = it->second;
    v.erase(std::remove(v.begin(), v.end(), address), v.end());
    if (v.empty()) {
        g_aliases->erase(it);
        g_state[h].store(g_state[h].load(std::memory_order_relaxed) & ~kAliased, std::memory_order_relaxed);
    }
}

std::atomic<uint64_t> g_faults{0}, g_protects{0}, g_protect_ns{0};
std::atomic<size_t> g_vmas{0}, g_vma_limit{0};
std::atomic<uint64_t> g_relaxes{0}, g_forced_opens{0};
std::atomic<bool> g_pressure{false};  // an mprotect/mmap just failed with ENOMEM: the monitor counts the VMAs now
std::atomic<uint64_t> g_last_relax_ns{0};
bool g_enabled = false;
bool g_handler = false;
struct sigaction g_old_segv{};

template <typename T>
T* table(size_t count) {
    void* p = mmap(nullptr, count * sizeof(T), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? nullptr : static_cast<T*>(p);
}

// La página del heap que se ve en a: >= 0, -2 si es un hueco de un pool virtual (ceros), -1 si no es del juego.
int64_t heap_page(uintptr_t a, bool* is_virtual = nullptr) {
    if (is_virtual) *is_virtual = false;
    if (a >= g_map && a < g_map + g_size) return static_cast<int64_t>((a - g_map) / kPage);
    const int n = g_virtual_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; i++) {
        const VirtualRange& v = g_virtual[i];
        if (a < v.base || a >= v.base + v.size) continue;
        if (is_virtual) *is_virtual = true;
        const uint32_t e = v.pages[(a - v.base) / kPage].load(std::memory_order_relaxed);
        return e ? static_cast<int64_t>(e) - 1 : -2;
    }
    return -1;
}

uintptr_t heap_address(int64_t page) { return g_map + static_cast<uintptr_t>(page) * kPage; }

// A watched page that is closed (read-only) and not open.
bool closed_watched(uintptr_t a) {
    const int64_t h = heap_page(a);
    if (h < 0) return false;
    const uint8_t s = g_state[h].load(std::memory_order_relaxed);
    return (s & kWatched) && !(s & kOpen);
}

// With g_lock; no allocation and no stdio (it runs in the SEGV handler). Makes the page at `a` writable.
// Opening one page in the middle of a closed VMA splits it in three, and at vm.max_map_count the kernel refuses (ENOMEM).
// Before, that made the fault handler give up (crash) and before_kernel_write skip the page (the kernel's read() into it
// failed with EFAULT: short or zeroed game data). Opening the whole closed run around it instead needs no split (it IS a
// VMA, or a few) and merges VMAs with their open neighbours: what failed because of too many VMAs now frees some. The run
// is marked open and with a new version, so the next collect() closes it again and reports it changed (a copy).
bool open_page_locked(uintptr_t a) {
    a &= ~(kPage - 1);
    if (mprotect(reinterpret_cast<void*>(a), kPage, PROT_READ | PROT_WRITE) == 0) return true;
    if (errno != ENOMEM) return false;
    g_pressure.store(true, std::memory_order_relaxed);
    constexpr size_t kReach = 4096;  // pages each way (16 MB); a longer run is opened in pieces as it faults
    uintptr_t lo = a, hi = a + kPage;
    for (size_t i = 0; i < kReach && closed_watched(lo - kPage); i++) lo -= kPage;
    for (size_t i = 0; i < kReach && closed_watched(hi); i++) hi += kPage;
    if (mprotect(reinterpret_cast<void*>(lo), hi - lo, PROT_READ | PROT_WRITE) != 0) return false;
    for (uintptr_t x = lo; x < hi; x += kPage)
        if (const int64_t h = heap_page(x); h >= 0) {
            g_version[h].fetch_add(1, std::memory_order_relaxed);
            g_state[h].fetch_or(kOpen, std::memory_order_relaxed);
        }
    g_forced_opens.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// Una escritura en memoria vigilada: se abre esa página (en esa dirección) y cuenta como cambio.
bool on_fault(uintptr_t a) {
    const int64_t h = heap_page(a);
    if (h < 0) return false;
    Lock lock;
    const uint8_t s = g_state[h].load(std::memory_order_relaxed);
    if (!(s & kWatched)) return false;
    if (!open_page_locked(a)) return false;
    g_version[h].fetch_add(1, std::memory_order_relaxed);
    g_state[h].fetch_or(kOpen, std::memory_order_relaxed);
    g_faults.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void on_segv(int sig, siginfo_t* info, void* ctx) {
    // El kernel de la Flip da SEGV_MAPERR (no ACCERR) al escribir en una página compartida de solo lectura: vale
    // cualquiera de los dos si la página está vigilada.
    if (info && (info->si_code == SEGV_ACCERR || info->si_code == SEGV_MAPERR) &&
        on_fault(reinterpret_cast<uintptr_t>(info->si_addr)))
        return;
    if (g_old_segv.sa_flags & SA_SIGINFO) {
        if (g_old_segv.sa_sigaction) g_old_segv.sa_sigaction(sig, info, ctx);
    } else if (g_old_segv.sa_handler == SIG_DFL) {
        signal(sig, SIG_DFL);
        raise(sig);
    } else if (g_old_segv.sa_handler != SIG_IGN) {
        g_old_segv.sa_handler(sig);
    }
}

// La primera vez que hace falta (con el manejador de crashes del loader ya puesto, que queda detrás).
void install_handler() {
    if (g_handler) return;
    g_handler = true;
    struct sigaction sa{};
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &g_old_segv);
}

// Tramos de direcciones que cerrar, juntando los seguidos.
void add_run(std::vector<std::pair<uintptr_t, size_t>>& runs, uintptr_t a, size_t len = kPage) {
    if (!runs.empty() && runs.back().first + runs.back().second == a)
        runs.back().second += len;
    else
        runs.push_back({a, len});
}

uint64_t now_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

// Cierra (solo lectura) los tramos y cuenta llamadas y tiempo (perfil de cargas del executor).
void protect_runs(const std::vector<std::pair<uintptr_t, size_t>>& runs) {
    if (runs.empty()) return;
    const uint64_t t0 = now_ns();
    for (auto [a, len] : runs) {
        if (mprotect(reinterpret_cast<void*>(a), len, PROT_READ) == 0) continue;
        // A writable alias can change the contents without a fault. Retry protection
        // and advance the physical page's version on its next collection.
        for (size_t offset = 0; offset < len; offset += kPage)
            if (const int64_t h = heap_page(a + offset); h >= 0)
                g_state[h].fetch_or(kOpen, std::memory_order_relaxed);
    }
    g_protect_ns.fetch_add(now_ns() - t0, std::memory_order_relaxed);
    g_protects.fetch_add(runs.size(), std::memory_order_relaxed);
}

size_t read_vma_limit() {
    size_t v = 0;
    if (FILE* f = fopen("/proc/sys/vm/max_map_count", "r")) {
        if (fscanf(f, "%zu", &v) != 1) v = 0;
        fclose(f);
    }
    return v;
}

// One line per VMA in /proc/self/maps, read in pieces (the kernel takes the map's lock per read, not for the whole file).
size_t count_vmas() {
    const int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    char buf[16384];
    size_t lines = 0;
    for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;)
        for (ssize_t i = 0; i < n; i++) lines += buf[i] == '\n';
    close(fd);
    return lines;
}

// With g_lock. Frees about `want` VMAs by opening the cheapest closed runs. Every closed run (a VMA) between open or
// unwatched neighbours is one VMA; opening it merges it with them and frees two (one at the edges). What it costs is a copy
// of the run's pages at the next check, so the short runs go first: freeing 20000 VMAs this way copies a few MB, not the
// whole mirror set (opening everything made every mirror copy whole again on the next frame, the cost of issue #13).
// Returns the pages opened.
size_t relax_locked(size_t want, size_t* runs_opened) {
    struct Run {
        size_t first, pages;
    };
    std::vector<Run> runs;
    const size_t n = g_size / kPage;
    for (size_t h = 0; h < n;) {
        const uint8_t s = g_state[h].load(std::memory_order_relaxed);
        if (!(s & kWatched) || (s & kOpen)) {
            h++;
            continue;
        }
        size_t e = h + 1;
        while (e < n) {
            const uint8_t t = g_state[e].load(std::memory_order_relaxed);
            if (!(t & kWatched) || (t & kOpen)) break;
            e++;
        }
        runs.push_back({h, e - h});
        h = e;
    }
    std::sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) { return a.pages != b.pages ? a.pages < b.pages : a.first < b.first; });
    std::vector<std::pair<uintptr_t, size_t>> heap_runs, alias_pages, alias_runs;
    size_t opened = 0, freed = 0;
    for (const Run& r : runs) {
        if (freed >= want) break;
        heap_runs.push_back({heap_address(static_cast<int64_t>(r.first)), r.pages * kPage});
        for (size_t h = r.first; h < r.first + r.pages; h++) {
            const uint8_t s = g_state[h].load(std::memory_order_relaxed);
            if (s & kAliased)
                if (auto it = g_aliases->find(static_cast<int64_t>(h)); it != g_aliases->end())
                    for (uintptr_t alias : it->second)
                        if (heap_page(alias) == static_cast<int64_t>(h)) alias_pages.push_back({alias, kPage});
            g_state[h].store(s | kOpen, std::memory_order_relaxed);
            g_version[h].fetch_add(1, std::memory_order_relaxed);
        }
        opened += r.pages;
        freed += 2;
    }
    std::sort(alias_pages.begin(), alias_pages.end());
    for (auto [a, len] : alias_pages) add_run(alias_runs, a, len);
    for (auto [a, len] : heap_runs) mprotect(reinterpret_cast<void*>(a), len, PROT_READ | PROT_WRITE);
    for (auto [a, len] : alias_runs) mprotect(reinterpret_cast<void*>(a), len, PROT_READ | PROT_WRITE);
    if (runs_opened) *runs_opened = heap_runs.size();
    return opened;
}

bool g_guard = false;

// Counts the VMAs when they could have grown (each fault or closed run adds at most two), not on a fixed 5 s: a mission
// entry closes tens of thousands of runs in a few seconds. Relaxes above 70 % down to 45 %.
void monitor_main() {
    const size_t limit = read_vma_limit();
    g_vma_limit.store(limit, std::memory_order_relaxed);
    int level = 0;
    int idle = 0;
    uint64_t last_ops = 0, next_relax_ns = 0;
    for (;;) {
        usleep(500 * 1000);
        const uint64_t ops = g_faults.load(std::memory_order_relaxed) + g_protects.load(std::memory_order_relaxed);
        const bool pressure = g_pressure.exchange(false, std::memory_order_relaxed);
        if (!pressure && ops - last_ops < 1500 && ++idle < 20) continue;  // (at most 3000 more VMAs; every 10 s anyway)
        idle = 0;
        last_ops = ops;
        const size_t n = count_vmas();
        if (!n) continue;
        g_vmas.store(n, std::memory_order_relaxed);
        if (!limit) continue;
        const int now = n * 100 >= limit * 85 ? 85 : n * 100 >= limit * 70 ? 70 : n * 100 >= limit * 50 ? 50 : 0;
        if (now != level) {
            printf("[watch] VMAs: %zu de %zu (%d%%)\n", n, limit, static_cast<int>(n * 100 / limit));
            level = now;
        }
        if ((now >= 70 || pressure) && now_ns() >= next_relax_ns) {
            nnsdk::watch::relax(pressure ? "mprotect ENOMEM" : "VMAs cerca del tope");
            // Still high after relaxing: the VMAs aren't the watch's (or its runs are all open already). Don't scan for nothing.
            next_relax_ns = now_ns() + (g_vmas.load(std::memory_order_relaxed) * 100 >= limit * 70 ? 30ull : 1ull) * 1000000000ull;
        }
    }
}

}  // namespace

void init_heap(uintptr_t map, size_t size) {
    g_enabled = !nnsdk::ini::on("no_write_watch");
    if (!g_enabled) return;
    g_version = table<std::atomic<uint32_t>>(size / kPage);
    g_state = table<std::atomic<uint8_t>>(size / kPage);
    if (!g_version || !g_state) {
        g_enabled = false;
        return;
    }
    g_map = map;
    g_size = size;
    g_aliases = new std::unordered_map<int64_t, std::vector<uintptr_t>>;  // (never freed: lives as long as the heap)
    g_guard = !nnsdk::ini::on("no_vma_guard");
    if (g_guard) std::thread(monitor_main).detach();
}

void heap_changed(uintptr_t address, size_t size) {
    if (!g_enabled) return;
    Lock lock;
    for (uintptr_t a = address & ~(kPage - 1); a < address + size; a += kPage)
        if (const int64_t h = heap_page(a); h >= 0) g_version[h].fetch_add(1, std::memory_order_relaxed);
}

void heap_forget(uintptr_t address, size_t size) {
    if (!g_enabled) return;
    Lock lock;
    for (uintptr_t a = address & ~(kPage - 1); a < address + size; a += kPage)
        if (const int64_t h = heap_page(a); h >= 0) {
            g_state[h].store(g_state[h].load(std::memory_order_relaxed) & kAliased, std::memory_order_relaxed);  // (its pool addresses still see it)
            g_version[h].fetch_add(1, std::memory_order_relaxed);
        }
}

void add_virtual_range(uintptr_t base, size_t size) {
    if (!g_enabled) return;
    Lock lock;
    const int n = g_virtual_count.load(std::memory_order_relaxed);
    if (n >= kMaxVirtual) return;
    auto* pages = table<std::atomic<uint32_t>>(size / kPage);
    if (!pages) return;
    g_virtual[n] = {base, size, pages};
    g_virtual_count.store(n + 1, std::memory_order_release);
}

void virtual_mapped(uintptr_t address, size_t size, uintptr_t heap) {
    if (!g_enabled) return;
    Lock lock;
    const int n = g_virtual_count.load(std::memory_order_relaxed);
    for (int i = 0; i < n; i++) {
        VirtualRange& v = g_virtual[i];
        if (address < v.base || address + size > v.base + v.size) continue;
        std::vector<std::pair<uintptr_t, size_t>> close;  // las seguidas, en un solo mprotect
        for (uintptr_t off = 0; off < size; off += kPage) {
            const int64_t h = heap ? heap_page(heap + off) : -1;
            std::atomic<uint32_t>& slot = v.pages[(address + off - v.base) / kPage];
            if (const uint32_t old = slot.load(std::memory_order_relaxed)) unalias(static_cast<int64_t>(old) - 1, address + off);
            slot.store(h >= 0 ? static_cast<uint32_t>(h + 1) : 0, std::memory_order_relaxed);
            if (h < 0) continue;
            (*g_aliases)[h].push_back(address + off);
            const uint8_t s = g_state[h].load(std::memory_order_relaxed);
            g_state[h].store(s | kAliased, std::memory_order_relaxed);
            // El mmap nuevo es escribible: si la página está vigilada y cerrada, aquí también se cierra.
            if ((s & kWatched) && !(s & kOpen)) add_run(close, address + off);
        }
        protect_runs(close);
        return;
    }
}

void before_kernel_write(void* p, size_t size) {
    if (!g_enabled || !g_handler || !size) return;
    const uintptr_t start = reinterpret_cast<uintptr_t>(p) & ~(kPage - 1), end = reinterpret_cast<uintptr_t>(p) + size;
    Lock lock;
    for (uintptr_t a = start; a < end; a += kPage) {
        const int64_t h = heap_page(a);
        if (h < 0) continue;
        const uint8_t s = g_state[h].load(std::memory_order_relaxed);
        if (!(s & kWatched)) continue;
        open_page_locked(a);
        g_version[h].fetch_add(1, std::memory_order_relaxed);
        g_state[h].fetch_or(kOpen, std::memory_order_relaxed);
    }
}

bool watchable(uintptr_t address, size_t size) {
    if (!g_enabled || !size) return false;
    bool v0 = false, v1 = false;
    // El rango entero en el heap o entero en un mismo pool virtual (las páginas sin mapear valen: se leen como ceros).
    if (heap_page(address, &v0) == -1 || heap_page(address + size - 1, &v1) == -1 || v0 != v1) return false;
    return !v0 || [&] {
        for (int i = 0; i < g_virtual_count.load(std::memory_order_acquire); i++)
            if (address >= g_virtual[i].base && address + size <= g_virtual[i].base + g_virtual[i].size) return true;
        return false;
    }();
}

void collect(uintptr_t address, size_t size, std::vector<uint64_t>& keys, std::vector<std::pair<size_t, size_t>>* runs) {
    install_handler();
    const size_t n = ((address & (kPage - 1)) + size + kPage - 1) / kPage;
    if (keys.size() != n) keys.assign(n, ~0ull);
    // Direcciones que cerrar: las del rango y, aparte, las del heap que un pool virtual ve en él. Antes iban en una sola
    // lista, alternadas (página del pool, su página del heap, la siguiente del pool…), y add_run nunca juntaba nada: un
    // espejo nuevo de 24 MB en un pool virtual eran 12288 mprotect de 4 KB, con el cerrojo tomado (el manejador de la
    // señal de cualquier hilo que escribiera en memoria vigilada esperaba detrás). Perfil del 4-11: 21700 en el envío que
    // carga el selector de personaje ("724.1 tramos cerrados por frame"), 10800 en la aldea y 60600 al entrar en la
    // misión. Ahora el rango va seguido (un tramo si no tiene huecos) y lo del heap se ordena y se junta (16 páginas
    // seguidas por tile de 64 KB como poco). <datos>/watch_per_page: como antes.
    const bool per_page = NVN_FLAG("watch_per_page");
    std::vector<std::pair<uintptr_t, size_t>> close, close_heap;
    {
        Lock lock;
        for (size_t p = 0; p < n; p++) {
            const uintptr_t a = (address & ~(kPage - 1)) + p * kPage;
            bool is_virtual = false;
            const int64_t h = heap_page(a, &is_virtual);
            uint64_t key = kZeroKey;
            if (h >= 0) {
                const uint8_t s = g_state[h].load(std::memory_order_relaxed);
                if (!(s & kWatched) || (s & kOpen)) {
                    g_state[h].store((s | kWatched) & ~kOpen, std::memory_order_relaxed);
                    g_version[h].fetch_add(1, std::memory_order_relaxed);
                    add_run(close, a);
                    if (is_virtual) add_run(per_page ? close : close_heap, heap_address(h));
                    // Every pool address that sees it too (still mapped to this page: a pool that was let go keeps its
                    // table, so the address is checked first), so a write there is caught as well
                    if (s & kAliased)
                        if (auto it = g_aliases->find(h); it != g_aliases->end())
                            for (uintptr_t alias : it->second)
                                if (alias != a && heap_page(alias) == h) add_run(per_page ? close : close_heap, alias);
                }
                key = static_cast<uint64_t>(h) << 32 | g_version[h].load(std::memory_order_relaxed);
            }
            if (keys[p] == key) continue;
            keys[p] = key;
            const size_t off = p * kPage - (address & (kPage - 1));
            if (runs) {
                const size_t begin = p ? off : 0, len = std::min<size_t>(size, off + kPage) - begin;
                if (!runs->empty() && runs->back().first + runs->back().second == begin)
                    runs->back().second += len;
                else
                    runs->push_back({begin, len});
            }
        }
        if (!close_heap.empty()) {
            std::sort(close_heap.begin(), close_heap.end());
            for (auto [a, len] : close_heap) add_run(close, a, len);  // tras las del rango
        }
        protect_runs(close);
    }
}

bool fully_mapped(uintptr_t address, size_t size) {
    if (!g_enabled || !size) return true;
    bool is_virtual = false;
    if (heap_page(address, &is_virtual) == -1 || !is_virtual) return true;
    for (uintptr_t a = address & ~(kPage - 1); a < address + size; a += kPage)
        if (heap_page(a) < 0) return false;
    return true;
}

bool relax(const char* why) {
    if (!g_enabled || !g_guard || !g_handler) return false;
    const uint64_t t0 = now_ns();
    // A burst of failures (every mmap of a streaming load can fail in a row): one scan is enough, the rest just retry.
    uint64_t last = g_last_relax_ns.load(std::memory_order_relaxed);
    if (last && t0 - last < 250000000ull) return false;
    g_last_relax_ns.store(t0, std::memory_order_relaxed);
    const size_t limit = g_vma_limit.load(std::memory_order_relaxed) ? g_vma_limit.load(std::memory_order_relaxed) : read_vma_limit();
    const size_t before = count_vmas();
    // How many to free: down to 45 % of the cap. Without a count or a cap, a fixed amount.
    const size_t target = limit ? limit * 45 / 100 : 0;
    const size_t want = before > target && limit ? before - target : 8192;
    size_t opened = 0, runs = 0;
    {
        Lock lock;
        opened = relax_locked(want, &runs);
    }
    g_relaxes.fetch_add(1, std::memory_order_relaxed);
    const double ms = static_cast<double>(now_ns() - t0) / 1e6;
    const size_t after = count_vmas();
    if (after) g_vmas.store(after, std::memory_order_relaxed);
    printf("[watch] vigilancia relajada (%s): %zu tramos (%zu KB) abiertos en %.1f ms, VMAs %zu -> %zu de %zu\n", why, runs, opened * kPage >> 10,
           ms, before, after, limit);
    return true;
}

size_t vmas() { return g_vmas.load(std::memory_order_relaxed); }
size_t vma_limit() { return g_vma_limit.load(std::memory_order_relaxed); }
uint64_t relaxes() { return g_relaxes.load(std::memory_order_relaxed); }
uint64_t forced_opens() { return g_forced_opens.load(std::memory_order_relaxed); }

uint64_t faults() { return g_faults.load(std::memory_order_relaxed); }
uint64_t protects() { return g_protects.load(std::memory_order_relaxed); }
uint64_t protect_ns() { return g_protect_ns.load(std::memory_order_relaxed); }

}  // namespace nnsdk::watch
