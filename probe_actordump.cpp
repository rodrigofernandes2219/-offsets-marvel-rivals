// probe_actordump.cpp — dump hex do actor inteiro para encontrar todos os offsets
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <cstdio>
#include <cstdint>
#include <vector>
#include <cstring>
#include <cmath>
#include "comm.hpp"
#include "offsets.hpp"

static bool PtrOk(uintptr_t p) { return p > 0x1000000ull && p < 0x7FFFFFFFFFFFull && (p & 7ull) == 0; }
struct Vec3 { double x, y, z; };

static void HexLine(const unsigned char* b, int len) {
    for (int i = 0; i < len; ++i) printf("%02X ", b[i]);
}

int main() {
    SetConsoleOutputCP(CP_UTF8);
    if (!mrv::comm::find_driver()) return 1;
    mrv::comm::process_id = mrv::comm::get_process_id(TEXT("Marvel-Win64-Shipping.exe"));
    if (!mrv::comm::process_id) return 1;

    uintptr_t base = mrv::comm::get_base();
    uintptr_t gw = 0;
    mrv::comm::try_read<uintptr_t>(base + Off::GWorld, gw);
    if (!PtrOk(gw)) { printf("GWorld invalido\n"); return 1; }

    uintptr_t level = 0;
    mrv::comm::try_read<uintptr_t>(gw + Off::PersistentLevel, level);
    uintptr_t data = 0; int32_t count = 0;
    mrv::comm::try_read<uintptr_t>(level + Off::Actors, data);
    mrv::comm::try_read<int32_t>(level + Off::Actors + 8, count);
    if (!PtrOk(data) || count <= 0 || count > 4000) return 1;

    std::vector<uintptr_t> actors(count);
    mrv::comm::read_buf(data, actors.data(), count * 8);

    unsigned char blk[0x240];
    int found = 0;
    for (int i = 0; i < count && found < 2; ++i) {
        const uintptr_t a = actors[i];
        if (!PtrOk(a)) continue;
        if (!mrv::comm::read_buf(a + Off::RootComponent, blk, sizeof(blk))) continue;
        uintptr_t root = 0, ps = 0;
        memcpy(&root, blk, 8);
        memcpy(&ps, blk + (Off::PlayerState - Off::RootComponent), 8);
        if (!PtrOk(root) || !PtrOk(ps)) continue;
        ++found;

        printf("\n=== actor=0x%llX ===\n", (unsigned long long)a);
        printf("root=0x%llX ps=0x%llX\n", (unsigned long long)root, (unsigned long long)ps);

        // dump actor 0x0-0x1000 em blocos de 64 bytes
        printf("  -- dump actor+0x000..0x800 --\n");
        unsigned char dump[0x800];
        if (mrv::comm::read_buf(a, dump, sizeof(dump))) {
            for (int o = 0; o < 0x800; o += 64) {
                printf("  +0x%03X: ", o);
                HexLine(dump + o, 64);
                printf("\n");
            }
        }
    }
    printf("\nfim\n");
    return 0;
}
