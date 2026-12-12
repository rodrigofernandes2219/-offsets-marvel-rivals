// probe_all.cpp — encontra todos os offsets de uma vez: mesh, ossos, vida, componentes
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
static bool SanePos(const Vec3& v) {
    const double m = std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
    return m > 50.0 && std::abs(v.x) < 4e6 && std::abs(v.y) < 4e6 && std::abs(v.z) < 2e6;
}

int main()
{
    SetConsoleOutputCP(CP_UTF8);
    if (!mrv::comm::find_driver()) { printf("driver nao encontrado\n"); return 1; }
    mrv::comm::process_id = mrv::comm::get_process_id(TEXT("Marvel-Win64-Shipping.exe"));
    if (!mrv::comm::process_id) { printf("jogo nao encontrado\n"); return 1; }
    printf("PID=%d\n", mrv::comm::process_id);

    uintptr_t base = mrv::comm::get_base();
    uintptr_t gw = 0;
    mrv::comm::try_read<uintptr_t>(base + Off::GWorld, gw);
    printf("GWorld=0x%llX\n", (unsigned long long)gw);
    if (!PtrOk(gw)) return 1;

    uintptr_t gs = 0;
    mrv::comm::try_read<uintptr_t>(gw + Off::GameState, gs);
    if (!PtrOk(gs)) { printf("GameState invalido\n"); return 1; }

    uintptr_t arr = 0; int32_t cnt = 0;
    mrv::comm::try_read<uintptr_t>(gs + 0x720, arr);
    mrv::comm::try_read<int32_t>(gs + 0x728, cnt);
    printf("PlayerArray=0x%llX count=%d\n", (unsigned long long)arr, cnt);
    if (!PtrOk(arr) || cnt <= 0 || cnt > 64) return 1;

    std::vector<uintptr_t> psList(cnt);
    mrv::comm::read_buf(arr, psList.data(), cnt * 8);

    // ---- 1. Nome ----
    printf("\n=== 1. NOME (PS+0x7C0) ===\n");
    for (int i = 0; i < cnt && i < 3; ++i)
    {
        int32_t num = 0; uintptr_t dp = 0;
        mrv::comm::try_read<int32_t>(psList[i] + 0x7C0, num);
        mrv::comm::try_read<uintptr_t>(psList[i] + 0x7C8, dp);
        wchar_t raw[32] = {};
        if (num > 0 && num < 33 && PtrOk(dp))
            mrv::comm::read_buf(dp, raw, num * 2);
        char nm[32] = {};
        for (int k = 0; k < num - 1 && k < 31; ++k) nm[k] = (char)raw[k];
        printf("  [%d] num=%d dp=0x%llX nome=\"%s\"\n", i, num, (unsigned long long)dp, nm);
    }

    // ---- 2. Pawn via AcknowledgedPawn ----
    printf("\n=== 2. PAWN / MESH ===\n");
    uintptr_t gi = 0;
    mrv::comm::try_read<uintptr_t>(gw + Off::OwningGameInstance, gi);
    uintptr_t lp = 0, pc = 0;
    if (PtrOk(gi))
    {
        mrv::comm::try_read<uintptr_t>(gi + Off::LocalPlayers, lp);
        if (PtrOk(lp))
            mrv::comm::try_read<uintptr_t>(lp + Off::PlayerController, pc);
    }
    printf("GI=0x%llX LP=0x%llX PC=0x%llX\n", (unsigned long long)gi, (unsigned long long)lp, (unsigned long long)pc);

    uintptr_t pawn = 0, pcm = 0;
    if (PtrOk(pc))
    {
        mrv::comm::try_read<uintptr_t>(pc + Off::AcknowledgedPawn, pawn);
        mrv::comm::try_read<uintptr_t>(pc + Off::PlayerCameraManager, pcm);
    }
    printf("Pawn=0x%llX PCM=0x%llX\n", (unsigned long long)pawn, (unsigned long long)pcm);

    if (PtrOk(pawn))
    {
        // varre pawn+0x2B0 ate +0xC00 procurando mesh (USkeletalMeshComponent)
        printf("\n  -- scan mesh no pawn --\n");
        unsigned char buf[0x100];
        for (int off = 0x2B0; off < 0xC00; off += 8)
        {
            uintptr_t v = 0;
            mrv::comm::try_read<uintptr_t>(pawn + off, v);
            if (!PtrOk(v)) continue;
            // mesh tem ComponentToWorld em +0x1B0 com quat unitario
            unsigned char c2w[0x40];
            if (!mrv::comm::read_buf(v + 0x1B0, c2w, sizeof(c2w))) continue;
            // quat em +0x00..+0x20 (4 doubles)
            double q[4] = {};
            memcpy(q, c2w, 32);
            const double n = q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3];
            if (n < 0.90 || n > 1.10) continue;
            // translation em +0x20
            Vec3 t{}; memcpy(&t, c2w + 0x20, 24);
            if (!SanePos(t)) continue;
            // verifica se tem TArray de transforms em algum offset comum
            printf("  pawn+0x%X = 0x%llX (quat ok, pos=%.0f,%.0f,%.0f)\n",
                   off, (unsigned long long)v, t.x, t.y, t.z);

            // procura ComponentSpaceTransforms: TArray {ptr, count, max} com count~60-200
            for (int mo = 0x400; mo < 0x1200; mo += 8)
            {
                uintptr_t mp = 0; int32_t mc = 0, mm = 0;
                mrv::comm::try_read<uintptr_t>(v + mo, mp);
                mrv::comm::try_read<int32_t>(v + mo + 8, mc);
                mrv::comm::try_read<int32_t>(v + mo + 12, mm);
                if (!PtrOk(mp) || mc < 20 || mc > 300 || mm < mc || mm > 400) continue;
                // le os primeiros transforms e ve se quat e unitario
                unsigned char tb[0xC0];
                if (!mrv::comm::read_buf(mp, tb, sizeof(tb))) continue;
                bool allUnit = true;
                for (int bi = 0; bi < 3; ++bi)
                {
                    double tq[4] = {};
                    memcpy(tq, tb + bi * 0x30, 32);
                    const double tn = tq[0]*tq[0]+tq[1]*tq[1]+tq[2]*tq[2]+tq[3]*tq[3];
                    if (tn < 0.90 || tn > 1.10) { allUnit = false; break; }
                }
                if (allUnit)
                    printf("    CST candidate mesh+0x%X ptr=0x%llX count=%d max=%d (stride~0x30)\n",
                           mo, (unsigned long long)mp, mc, mm);
            }
            break; // so o primeiro mesh encontrado
        }
    }

    // ---- 3. Links: actor+RootComponent+PlayerState ----
    printf("\n=== 3. LINKS / ACTOR ===\n");
    uintptr_t level = 0;
    mrv::comm::try_read<uintptr_t>(gw + Off::PersistentLevel, level);
    uintptr_t data = 0; int32_t count = 0, maxCount = 0;
    mrv::comm::try_read<uintptr_t>(level + Off::Actors, data);
    mrv::comm::try_read<int32_t>(level + Off::Actors + 8, count);
    mrv::comm::try_read<int32_t>(level + Off::Actors + 12, maxCount);
    printf("Level=0x%llX count=%d max=%d\n", (unsigned long long)level, count, maxCount);
    if (!PtrOk(data) || count <= 0 || count > 4000) return 1;

    std::vector<uintptr_t> actors(count);
    mrv::comm::read_buf(data, actors.data(), count * 8);

    // acha o actor do primeiro PS conhecido
    unsigned char blk[0x240];
    int found = 0;
    for (int i = 0; i < count && found < 3; ++i)
    {
        const uintptr_t a = actors[i];
        if (!PtrOk(a)) continue;
        if (!mrv::comm::read_buf(a + Off::RootComponent, blk, sizeof(blk))) continue;
        uintptr_t root = 0, ps = 0;
        memcpy(&root, blk, 8);
        memcpy(&ps, blk + (Off::PlayerState - Off::RootComponent), 8);
        if (!PtrOk(root) || !PtrOk(ps)) continue;

        // verifica se ps esta na lista
        bool inList = false;
        for (auto& p : psList) if (p == ps) { inList = true; break; }
        if (!inList) continue;
        ++found;

        // RootWorldPos
        unsigned char pb[0x40];
        Vec3 t{};
        bool posOk = false;
        if (mrv::comm::read_buf(root + 0x1B0, pb, sizeof(pb)))
        {
            memcpy(&t, pb + 0x20, 24);
            posOk = SanePos(t);
        }
        printf("  actor=0x%llX root=0x%llX ps=0x%llX pos=(%.0f,%.0f,%.0f) ok=%d\n",
               (unsigned long long)a, (unsigned long long)root, (unsigned long long)ps,
               t.x, t.y, t.z, posOk);

        // procura mesh neste actor (offset ~0x798 do pawn)
        printf("  -- scan mesh no actor --\n");
        for (int off = 0x2B0; off < 0xA00; off += 8)
        {
            uintptr_t mv = 0;
            mrv::comm::try_read<uintptr_t>(a + off, mv);
            if (!PtrOk(mv)) continue;
            unsigned char c2w[0x40];
            if (!mrv::comm::read_buf(mv + 0x1B0, c2w, sizeof(c2w))) continue;
            double q[4] = {};
            memcpy(q, c2w, 32);
            const double n = q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3];
            if (n < 0.90 || n > 1.10) continue;
            Vec3 mt{}; memcpy(&mt, c2w + 0x20, 24);
            if (!SanePos(mt)) continue;
            printf("    actor+0x%X = 0x%llX mesh? pos=(%.0f,%.0f,%.0f)\n",
                   off, (unsigned long long)mv, mt.x, mt.y, mt.z);

            // CST scan
            for (int mo = 0x400; mo < 0x1400; mo += 8)
            {
                uintptr_t mp = 0; int32_t mc = 0, mm = 0;
                mrv::comm::try_read<uintptr_t>(mv + mo, mp);
                mrv::comm::try_read<int32_t>(mv + mo + 8, mc);
                mrv::comm::try_read<int32_t>(mv + mo + 12, mm);
                if (!PtrOk(mp) || mc < 20 || mc > 300 || mm < mc || mm > 400) continue;
                unsigned char tb[0xC0];
                if (!mrv::comm::read_buf(mp, tb, sizeof(tb))) continue;
                bool allUnit = true;
                for (int bi = 0; bi < 3; ++bi)
                {
                    double tq[4] = {};
                    memcpy(tq, tb + bi * 0x30, 32);
                    const double tn = tq[0]*tq[0]+tq[1]*tq[1]+tq[2]*tq[2]+tq[3]*tq[3];
                    if (tn < 0.90 || tn > 1.10) { allUnit = false; break; }
                }
                if (allUnit)
                    printf("      CST mesh+0x%X ptr=0x%llX count=%d max=%d\n",
                           mo, (unsigned long long)mp, mc, mm);
            }
            break;
        }

        // procura TArray de componentes no actor
        printf("  -- scan componentes no actor --\n");
        for (int off = 0x200; off < 0x800; off += 8)
        {
            uintptr_t cp = 0; int32_t cc = 0, cm = 0;
            mrv::comm::try_read<uintptr_t>(a + off, cp);
            mrv::comm::try_read<int32_t>(a + off + 8, cc);
            mrv::comm::try_read<int32_t>(a + off + 12, cm);
            if (!PtrOk(cp) || cc < 3 || cc > 80 || cm < cc || cm > 100) continue;
            // le os primeiros e ve se sao ponteiros validos
            uintptr_t first = 0;
            mrv::comm::try_read<uintptr_t>(cp, first);
            if (!PtrOk(first)) continue;
            printf("    actor+0x%X = TArray ptr=0x%llX count=%d max=%d first=0x%llX\n",
                   off, (unsigned long long)cp, cc, cm, (unsigned long long)first);
        }
    }

    printf("\nfim\n");
    return 0;
}
