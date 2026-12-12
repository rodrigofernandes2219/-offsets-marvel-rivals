// Diagnostico do FNamePool da Marvel (rode com o rage PARADO - driver tem um dono so).
//  1) le a cabeca do pool no RVA medido (MaxChunkIndex/ByteCursor/blocos)
//  2) despeja bloco 0 e bloco 1 e decodifica as entradas como [u32][u16 len<<1][ANSI]
//  3) pega indices FName de atores VIVOS e testa as regras de enderecimento:
//     A) index = offset em bytes   -> blocos[idx>>18] + (idx & 0x3FFFF)
//     B) index = indice de entrada -> blocos[idx>>16] + (idx & 0xFFFF)*4
//     em cada regra testa cabecalho em +0 (u16) ou +4 (u32 self + u16)
// Todas as leituras sao em pedacos de no maximo 0x200 bytes (limite real medido
// do driver) e o volume total e deliberadamente pequeno.
#include "comm.hpp"
#include "offsets.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static FILE* g_out = nullptr;

static void P(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fputs(buf, stdout);
    if (g_out) { fputs(buf, g_out); fflush(g_out); }
}

static bool PtrOk(uintptr_t v) { return v >= 0x10000 && v <= 0x7FFFFFFFFFFF; }

// leitura em pedacos de 0x200 (o driver devolve buffer zerado acima disso)
static int ReadSafe(uintptr_t addr, unsigned char* dst, int n)
{
    int got = 0;
    while (got < n)
    {
        const DWORD take = (DWORD)(n - got < 0x200 ? n - got : 0x200);
        memset(dst + got, 0, take);
        if (!mrv::comm::read_buf(addr + got, dst + got, take)) { memset(dst + got, 0, take); break; }
        got += (int)take;
    }
    return got;
}

static void HexDump(const char* label, const unsigned char* b, int n, uintptr_t at)
{
    P("%s @0x%llX:\n", label, (unsigned long long)at);
    for (int i = 0; i < n; i += 16)
    {
        char ascii[17] = {};
        for (int j = 0; j < 16 && i + j < n; ++j) { unsigned char c = b[i + j]; ascii[j] = (c >= 32 && c < 127) ? (char)c : '.'; }
        P("  %04X  %02X%02X%02X%02X %02X%02X%02X%02X %02X%02X%02X%02X %02X%02X%02X%02X  |%s|\n",
          i, b[i], b[i + 1], b[i + 2], b[i + 3], b[i + 4], b[i + 5], b[i + 6], b[i + 7],
          b[i + 8], b[i + 9], b[i + 10], b[i + 11], b[i + 12], b[i + 13], b[i + 14], b[i + 15], ascii);
    }
}

static uint32_t Ld32(const unsigned char* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t Ld16(const unsigned char* p) { uint16_t v; memcpy(&v, p, 2); return v; }

// pega o texto a partir de uma entrada ja localizada. hdrOff = 0 (u16 logo no inicio)
// ou 4 (u32 self antes do u16). Devolve "" se nao parecer nome.
static bool EntryText(const unsigned char* p, int avail, int hdrOff, std::string& out)
{
    if (avail < hdrOff + 2) return false;
    const uint16_t hdr = Ld16(p + hdrOff);
    const bool wide = (hdr & 0x8000) != 0;
    const int len = hdr >> 1;
    if (len <= 0 || len > 48) return false;
    const int strOff = hdrOff + 2;
    const int need = strOff + (wide ? len * 2 : len);
    if (need > avail) return false;
    char s[64] = {};
    if (wide)
    {
        for (int i = 0; i < len; ++i) { const wchar_t c = (wchar_t)Ld16(p + strOff + i * 2); s[i] = (c < 32 || c > 126) ? '?' : (char)c; }
    }
    else
    {
        for (int i = 0; i < len; ++i) { const unsigned char c = p[strOff + i]; s[i] = (c < 32 || c > 126) ? '?' : (char)c; }
    }
    s[len] = 0;
    out = s;
    return true;
}

struct Rule
{
    const char* name;
    int bits;      // idx >> bits = bloco
    int scale;     // offset no bloco = (idx & mask) * scale
    int hdrOff;    // 0 = u16 header no inicio; 4 = u32 + u16
};

static const Rule kRules[] = {
    { "A bits18 escala1 hdr0", 18, 1, 0 },
    { "A bits18 escala1 hdr4", 18, 1, 4 },
    { "B bits16 escala4 hdr0", 16, 4, 0 },
    { "B bits16 escala4 hdr4", 16, 4, 4 },
    { "C bits17 escala2 hdr4", 17, 2, 4 },
};

// pool
static uintptr_t g_blocks = 0;
static int g_numBlocks = 0;
static std::vector<uintptr_t> g_blk;

static bool PoolInit(uintptr_t base)
{
    const uintptr_t head = base + 0x0FAFD8C0;
    unsigned char h[0x20] = {};
    if (ReadSafe(head, h, 0x20) < 0x20) { P("cabeca do pool ilegivel\n"); return false; }
    HexDump("cabeca do pool (base+0xFAFD8C0)", h, 0x20, head);
    const uint32_t maxIdx = Ld32(h + 8), cursor = Ld32(h + 0xC);
    P("MaxChunkIndex(+0x8)=0x%X(%u)  ByteCursor(+0xC)=0x%X(%u)\n", maxIdx, maxIdx, cursor, cursor);
    g_blocks = head + 0x10;
    g_numBlocks = (maxIdx >= 1 && maxIdx < 4096) ? (int)maxIdx + 1 : 0;
    if (!g_numBlocks) { P("numBlocks invalido\n"); return false; }
    g_blk.assign(g_numBlocks, 0);
    // le os ponteiros em blocos de 64 (512 bytes por leitura)
    int valid = 0;
    for (int at = 0; at < g_numBlocks; at += 64)
    {
        const int n = (g_numBlocks - at < 64) ? (g_numBlocks - at) : 64;
        std::vector<unsigned char> raw(n * 8, 0);
        if (ReadSafe(g_blocks + (uintptr_t)at * 8, raw.data(), n * 8) < n * 8) break;
        for (int k = 0; k < n; ++k)
        {
            uintptr_t v = 0; memcpy(&v, raw.data() + k * 8, 8);
            g_blk[at + k] = PtrOk(v) ? v : 0;
            if (g_blk[at + k]) ++valid;
        }
    }
    P("blocos: %d esperados, %d ponteiros validos\n", g_numBlocks, valid);
    if (valid < 2) return false;
    for (int i = 0; i < valid && i < 4; ++i) P("  blocos[%d]=0x%llX\n", i, (unsigned long long)g_blk[i]);
    const int first = g_blk[0] ? 0 : -1;
    if (first == 0 && g_blk[1]) P("  dist bloco1-bloco0 = 0x%llX\n", (unsigned long long)(g_blk[1] - g_blk[0]));
    if (g_blk[2] && g_blk[3]) P("  dist bloco3-bloco2 = 0x%llX\n", (unsigned long long)(g_blk[3] - g_blk[2]));
    return true;
}

// anda o bloco 0 em pedacos e imprime as entradas validas no formato medido
static void DumpBlock0Entries(uintptr_t blk, int bytes)
{
    std::vector<unsigned char> buf(bytes, 0);
    if (ReadSafe(blk, buf.data(), bytes) < 64) { P("  bloco ilegivel\n"); return; }
    P("  entradas do bloco (varre %d bytes):\n", bytes);
    int shown = 0, jumps = 0;
    int32_t lastSlot = -1;
    for (int off = 0; off + 8 <= bytes && shown < 40; off += 4)
    {
        const uint32_t self = Ld32(buf.data() + off);
        if ((int32_t)self != off / 4) continue;
        std::string s;
        if (!EntryText(buf.data() + off, bytes - off, 4, s)) continue;
        const int32_t slot = off / 4;
        if (lastSlot >= 0) { ++jumps; if (slot - lastSlot > 1) P("    (salto de %d slots antes de '%s')\n", slot - lastSlot, s.c_str()); }
        P("    slot %4d off 0x%05X len %2d '%s'\n", slot, off, (int)s.size(), s.c_str());
        lastSlot = slot;
        ++shown;
    }
    if (!shown) P("    nenhuma entrada [u32 self][u16] no cabecalho esperado\n");
    // mesma varredura assumindo u16 header direto no offset (formato classico)
    P("  varredura alternativa (u16 header em +0):\n");
    int shown2 = 0;
    for (int off = 0; off + 4 <= bytes && shown2 < 20; off += 2)
    {
        std::string s;
        if (!EntryText(buf.data() + off, bytes - off, 0, s)) continue;
        if (s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_/.: ") != std::string::npos) continue;
        P("    off 0x%05X '%s'\n", off, s.c_str());
        ++shown2;
    }
}

static uintptr_t EntryAddr(const Rule& r, int32_t idx)
{
    const int chunk = idx >> r.bits;
    if (chunk < 0 || chunk >= (int)g_blk.size()) return 0;
    const int32_t inBlk = idx & ((1 << r.bits) - 1);
    const uintptr_t off = (uintptr_t)inBlk * r.scale;
    if (off >= 0x40000) return 0;
    return g_blk[chunk] + off;
}

static std::string Decode(const Rule& r, int32_t idx, int32_t number)
{
    const uintptr_t addr = EntryAddr(r, idx);
    if (!addr) return "";
    unsigned char raw[0x80] = {};
    if (ReadSafe(addr, raw, 0x40) < 6) return "";
    std::string s;
    if (!EntryText(raw, 0x40, r.hdrOff, s)) return "";
    if (number > 0) s += "_" + std::to_string(number - 1);
    return s;
}

int main()
{
    g_out = fopen("sdk_names.txt", "w");
    if (!mrv::comm::find_driver()) { P("driver nao aberto\n"); return 1; }
    const int pid = mrv::comm::get_process_id(mrv::comm::target_process_name);
    if (!pid) { P("jogo nao encontrado\n"); return 1; }
    mrv::comm::process_id = pid;
    mrv::comm::base_address = mrv::comm::get_base();
    if (!mrv::comm::base_address) { P("base falhou\n"); return 1; }
    const uintptr_t base = mrv::comm::base_address;
    P("base=0x%llX pid=%d\n\n", (unsigned long long)base, pid);

    if (!PoolInit(base)) { P("pool nao inicializado\n"); fclose(g_out); return 2; }

    P("\n=== bloco 0 ===\n");
    DumpBlock0Entries(g_blk[0], 0x400);
    P("\n=== bloco 1 (comeco) ===\n");
    {
        unsigned char b[0x100] = {};
        if (ReadSafe(g_blk[1], b, 0x100) >= 0x40) HexDump("bloco 1 cru", b, 0x80, g_blk[1]);
    }

    // indices reais dos atores vivos
    uintptr_t world = 0;
    mrv::comm::try_read<uintptr_t>(base + Off::GWorld, world);
    uintptr_t lvl = 0, actors = 0; int32_t cnt = 0;
    if (PtrOk(world))
    {
        mrv::comm::try_read<uintptr_t>(world + Off::PersistentLevel, lvl);
        if (PtrOk(lvl))
        {
            mrv::comm::try_read<uintptr_t>(lvl + Off::Actors, actors);
            mrv::comm::try_read<int32_t>(lvl + Off::Actors + 8, cnt);
        }
    }
    P("\nworld=0x%llX level=0x%llX actors=0x%llX cnt=%d\n", (unsigned long long)world,
      (unsigned long long)lvl, (unsigned long long)actors, cnt);
    if (!PtrOk(actors) || cnt <= 0 || cnt > 20000) { P("atores indisponiveis (em partida?)\n"); fclose(g_out); return 3; }

    const int take = cnt < 48 ? cnt : 48;
    std::vector<uintptr_t> av(take, 0);
    if (ReadSafe(actors, reinterpret_cast<unsigned char*>(av.data()), take * 8) < take * 8)
        { P("array de atores ilegivel\n"); fclose(g_out); return 3; }

    struct Sample { uintptr_t obj; int32_t idx; int32_t num; uintptr_t cls; int32_t cidx; };
    std::vector<Sample> samples;
    for (int i = 0; i < take && (int)samples.size() < 16; ++i)
    {
        if (!PtrOk(av[i])) continue;
        Sample s{};
        s.obj = av[i];
        if (!mrv::comm::try_read<int32_t>(av[i] + 0x18, s.idx)) continue;
        mrv::comm::try_read<int32_t>(av[i] + 0x1C, s.num);
        mrv::comm::try_read<uintptr_t>(av[i] + 0x10, s.cls);
        if (PtrOk(s.cls)) mrv::comm::try_read<int32_t>(s.cls + 0x18, s.cidx);
        if (s.idx < 0 || s.idx > 0x4000000) continue;
        samples.push_back(s);
    }
    P("\n--- indices FName coletados de atores vivos ---\n");
    for (const Sample& s : samples)
        P("  obj=0x%llX idx=%d (0x%X) num=%d classe idx=%d (0x%X)\n",
          (unsigned long long)s.obj, s.idx, s.idx, s.num, s.cidx, s.cidx);

    P("\n--- regras ---\n");
    for (const Rule& r : kRules)
    {
        int bom = 0;
        P("  [%s]\n", r.name);
        for (size_t k = 0; k < samples.size(); ++k)
        {
            const std::string nm = Decode(r, samples[k].idx, samples[k].num);
            const std::string cm = Decode(r, samples[k].cidx, 0);
            if (nm.size() > 2 && nm.find('?') == std::string::npos) ++bom;
            if (k < 8) P("    idx=%d -> '%s' | classe idx=%d -> '%s'\n",
                         samples[k].idx, nm.c_str(), samples[k].cidx, cm.c_str());
        }
        P("    -> %d/%d nomes de ator legiveis\n", bom, (int)samples.size());
    }

    // sanity: as regras devem decodificar os nomes iniciais conhecidos no bloco 0
    P("\n--- nomes iniciais pelo idx (regra A hdr4 / B hdr4) ---\n");
    for (const Rule& r : kRules)
    {
        if (r.hdrOff != 4) continue;
        P("  [%s]\n", r.name);
        for (int32_t probe : { 0, 1, 2, 3, 8, 12, 13, 18, 23, 32, 39 })
            P("    idx %3d -> '%s'\n", probe, Decode(r, probe, 0).c_str());
    }

    P("\ndone: reads=%llu fails=%llu\n", mrv::comm::stat_reads.load(), mrv::comm::stat_read_fail.load());
    if (g_out) fclose(g_out);
    return 0;
}
