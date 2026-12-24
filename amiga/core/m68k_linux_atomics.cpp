// 64-bit atomics for the draw benchmark's m68k Linux build (a single-threaded test program under qemu-user;
// the cross toolchain ships no libatomic). Not used by the Amiga build.
#if defined(__m68k__) && defined(__linux__)
    #include <cstdint>
extern "C" {
uint64_t bench_atomic_load(const volatile void* p, int) __asm__("__atomic_load_8");
void bench_atomic_store(volatile void* p, uint64_t v, int) __asm__("__atomic_store_8");
uint64_t bench_atomic_fetch_add(volatile void* p, uint64_t v, int) __asm__("__atomic_fetch_add_8");
uint64_t bench_atomic_exchange(volatile void* p, uint64_t v, int) __asm__("__atomic_exchange_8");
bool bench_atomic_cas(volatile void* p, void* expected, uint64_t v, bool, int, int) __asm__("__atomic_compare_exchange_8");

uint64_t bench_atomic_load(const volatile void* p, int)
{
    return *static_cast<const volatile uint64_t*>(p);
}
void bench_atomic_store(volatile void* p, uint64_t v, int)
{
    *static_cast<volatile uint64_t*>(p) = v;
}
uint64_t bench_atomic_fetch_add(volatile void* p, uint64_t v, int)
{
    auto* q = static_cast<volatile uint64_t*>(p);
    const uint64_t old = *q;
    *q = old + v;
    return old;
}
uint64_t bench_atomic_exchange(volatile void* p, uint64_t v, int)
{
    auto* q = static_cast<volatile uint64_t*>(p);
    const uint64_t old = *q;
    *q = v;
    return old;
}
bool bench_atomic_cas(volatile void* p, void* expected, uint64_t v, bool, int, int)
{
    auto* q = static_cast<volatile uint64_t*>(p);
    auto* e = static_cast<uint64_t*>(expected);
    if (*q == *e)
    {
        *q = v;
        return true;
    }
    *e = *q;
    return false;
}
}
#endif
